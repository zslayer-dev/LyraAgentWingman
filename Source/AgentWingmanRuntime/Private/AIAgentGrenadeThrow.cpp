#include "AIAgentGrenadeThrow.h"

#include "AIAgentSettings.h"
#include "AgentWingmanLog.h"
#include "DrawDebugHelpers.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "Teams/LyraTeamSubsystem.h"

#if !(UE_BUILD_SHIPPING || UE_BUILD_TEST)
static TAutoConsoleVariable<bool> CVarAgentWingmanDebugGrenadePath(
	TEXT("AgentWingman.Debug.GrenadePath"),
	false,
	TEXT("시험용: 1이면 수류탄을 던질 때 고른 궤적(초록), 막힌 후보(빨강), 목표점(노랑)을 5초 동안 그린다(Development 전용)."));
#endif

namespace AgentWingman::Grenade
{
	namespace ThrowPrivate
	{
		/** 경로 검사 구의 반경(cm). B_Grenade의 충돌은 반경 5, 반높이 9 캡슐(태그 속성)이라 조금 넉넉하게 본다. */
		constexpr float PathRadius = 10.f;
		/** 목표점을 바닥에서 띄우는 높이. 구가 바닥에 먼저 닿지 않게 반경보다 조금 높게. */
		constexpr double TargetLift = PathRadius + 2.0;
		/** 목표점에서 이 거리 안의 바닥에 닿으면 도착으로 본다. */
		constexpr double ArrivalTolerance = 100.0;
		/** 걸을 수 있는 정도로 평평하면 바닥(약 45도). 목표 바로 앞의 벽을 도착으로 보지 않게. */
		constexpr double FloorNormalZ = 0.7;
		/** 목표 근처의 적으로 보는 거리. B_Grenade의 폭발 반경(태그 속성). */
		constexpr double ExplosionRadius = 450.0;
		constexpr float PathSimFrequency = 30.f;
		constexpr float DebugDrawSeconds = 5.f;

		/** 목표의 발밑. 폭발 지점에서 대상까지 시야 트레이스가 있어(핀 연결) 바닥보다 조금 위를 노린다. */
		FVector FindTargetPoint(const UWorld& World, const AActor& Target, const APawn& Thrower)
		{
			if (const APawn* TargetPawn = Cast<APawn>(&Target))
			{
				return TargetPawn->GetNavAgentLocation() + FVector(0.0, 0.0, TargetLift);
			}

			// 거점 등은 액터 위치가 바닥이 아닐 수 있다.
			const FVector Origin = Target.GetActorLocation();
			FCollisionQueryParams Query(SCENE_QUERY_STAT(AgentWingmanGrenadeTarget), /*bInTraceComplex=*/false, &Target);
			Query.AddIgnoredActor(&Thrower);
			FHitResult Hit;
			const bool bFoundFloor = World.LineTraceSingleByChannel(Hit, Origin + FVector(0.0, 0.0, 50.0), Origin - FVector(0.0, 0.0, 500.0), ECC_WorldStatic, Query);
			return (bFoundFloor ? Hit.ImpactPoint : Origin) + FVector(0.0, 0.0, TargetLift);
		}

		/**
		 * 목표 근처의 다른 적에게 닿는지. B_Grenade는 다른 팀에 닿으면 바로 터지므로(PIE 확인) 목표도 폭발 반경 안이면 막힌 것이 아니다.
		 * 동료와 너무 가까운 곳에서 터지는 것은 뺀다.
		 */
		bool HitsEnemyNearTarget(const FHitResult& Hit, const APawn& Thrower, const FVector& TargetPoint, double MinDistance)
		{
			const APawn* HitPawn = Cast<APawn>(Hit.GetActor());
			const ULyraTeamSubsystem* Teams = Thrower.GetWorld()->GetSubsystem<ULyraTeamSubsystem>();
			return HitPawn && Teams && Teams->CompareTeams(&Thrower, HitPawn) == ELyraTeamComparison::DifferentTeams
				&& FVector::Dist(Hit.Location, TargetPoint) <= ExplosionRadius
				&& FVector::Dist(Hit.Location, Thrower.GetActorLocation()) >= MinDistance;
		}

		bool HasArrived(const FHitResult& Hit, const APawn& Thrower, const AActor& Target, const FVector& TargetPoint, double MinDistance)
		{
			return Hit.GetActor() == &Target
				|| HitsEnemyNearTarget(Hit, Thrower, TargetPoint, MinDistance)
				|| (Hit.ImpactNormal.Z >= FloorNormalZ && FVector::Dist(Hit.Location, TargetPoint) <= ArrivalTolerance);
		}

		void DrawPath(const UWorld& World, const FPredictProjectilePathResult& Path, const FColor& Color)
		{
#if !(UE_BUILD_SHIPPING || UE_BUILD_TEST)
			if (!CVarAgentWingmanDebugGrenadePath.GetValueOnGameThread())
			{
				return;
			}
			for (int32 Index = 1; Index < Path.PathData.Num(); ++Index)
			{
				DrawDebugLine(&World, Path.PathData[Index - 1].Location, Path.PathData[Index].Location, Color, false, DebugDrawSeconds, SDPG_Foreground, 2.f);
			}
#endif
		}

		void DrawTarget(const UWorld& World, const FVector& TargetPoint)
		{
#if !(UE_BUILD_SHIPPING || UE_BUILD_TEST)
			if (CVarAgentWingmanDebugGrenadePath.GetValueOnGameThread())
			{
				DrawDebugSphere(&World, TargetPoint, 20.f, 12, FColor::Yellow, false, DebugDrawSeconds, SDPG_Foreground, 2.f);
			}
#endif
		}
	}

	TArray<FLaunchCandidate> BuildLaunchCandidates(const FVector& Start, const FVector& Target, const FBallisticLimits& Limits)
	{
		TArray<FLaunchCandidate> Candidates;
		if (Start.ContainsNaN() || Target.ContainsNaN() || Limits.MaxFlightSeconds <= 0.0 || Limits.StepSeconds <= 0.0)
		{
			return Candidates;
		}

		const FVector Delta = Target - Start;
		const FVector Gravity(0.0, 0.0, Limits.GravityZ);
		// 마지막 후보는 항상 상한 시간이다(가장 멀리 닿는 후보가 간격 때문에 빠지지 않게).
		const int32 Count = FMath::Max(FMath::CeilToInt32(Limits.MaxFlightSeconds / Limits.StepSeconds - UE_KINDA_SMALL_NUMBER), 1);
		for (int32 Index = 1; Index <= Count; ++Index)
		{
			FLaunchCandidate Candidate;
			Candidate.FlightSeconds = FMath::Min(Index * Limits.StepSeconds, Limits.MaxFlightSeconds);
			// Delta = V*t + g*t^2/2
			Candidate.Velocity = (Delta - Gravity * (0.5 * FMath::Square(Candidate.FlightSeconds))) / Candidate.FlightSeconds;
			if (IsLaunchVelocityUsable(Candidate.Velocity, Limits.MaxSpeed))
			{
				Candidates.Add(Candidate);
			}
		}
		return Candidates;
	}

	bool IsLaunchVelocityUsable(const FVector& Velocity, double MaxSpeed)
	{
		return !Velocity.ContainsNaN() && !Velocity.IsNearlyZero() && Velocity.Size() <= MaxSpeed + UE_KINDA_SMALL_NUMBER;
	}

	FVector GetSpawnLocation(const AActor& Thrower)
	{
		return Thrower.GetActorLocation() + Thrower.GetActorForwardVector() * 5.0 + Thrower.GetActorUpVector() * 25.0;
	}

	bool FindThrow(const APawn& Thrower, const AActor& Target, FThrow& OutThrow, FString& OutReason, bool bLog)
	{
		using namespace ThrowPrivate;

		const UWorld* World = Thrower.GetWorld();
		if (!World)
		{
			OutReason = TEXT("NoWorld");
			return false;
		}

		const UAIAgentSettings* Settings = GetDefault<UAIAgentSettings>();
		FBallisticLimits Limits;
		Limits.MaxSpeed = Settings->GrenadeMaxSpeed;
		Limits.MaxFlightSeconds = Settings->GrenadeFuseSeconds - Settings->GrenadeFuseMarginSeconds;
		// B_Grenade의 중력 배율은 1(태그 속성).
		Limits.GravityZ = World->GetGravityZ();

		const FVector Start = GetSpawnLocation(Thrower);
		const FVector TargetPoint = FindTargetPoint(*World, Target, Thrower);
		// 조준은 실행기의 CastAbility 단계가 먼저 끝낸다. Debug.ThrowGrenade는 조준 없이 던지므로 각도를 남긴다.
		const double FacingError = FMath::Abs(FMath::FindDeltaAngleDegrees(Thrower.GetActorRotation().Yaw, (TargetPoint - Start).Rotation().Yaw));
		DrawTarget(*World, TargetPoint);

		// Lyra는 자기 피해를 허용한다(LyraTeamSubsystem.cpp:345~353). 폭발 반경에 튕김 여유를 더한 거리 안으로는 던지지 않는다.
		const double MinDistance = Settings->GrenadeMinDistance;
		const double ThrowDistance = FVector::Dist(Thrower.GetActorLocation(), TargetPoint);
		if (ThrowDistance < MinDistance)
		{
			OutReason = ReasonTooClose;
			UE_CLOG(bLog, LogAgentWingman, Log, TEXT("Grenade not planned: Reason=%s Target=%s Distance=%.0f Min=%.0f"), *OutReason, *GetNameSafe(&Target), ThrowDistance, MinDistance);
			return false;
		}

		const TArray<FLaunchCandidate> Candidates = BuildLaunchCandidates(Start, TargetPoint, Limits);
		int32 BlockedCount = 0;
		const AActor* FirstBlocker = nullptr;
		for (const FLaunchCandidate& Candidate : Candidates)
		{
			// B_Grenade의 메시는 WorldDynamic으로 움직인다(PIE 로그로 확인하는 값). 투척자는 B_Grenade도 무시한다(핀 연결).
			FPredictProjectilePathParams Params(PathRadius, Start, Candidate.Velocity, static_cast<float>(Candidate.FlightSeconds), ECC_WorldDynamic, const_cast<APawn*>(&Thrower));
			Params.SimFrequency = PathSimFrequency;
			Params.OverrideGravityZ = static_cast<float>(Limits.GravityZ);
			FPredictProjectilePathResult Path;
			const bool bHit = UGameplayStatics::PredictProjectilePath(World, Params, Path);
			if (!bHit || HasArrived(Path.HitResult, Thrower, Target, TargetPoint, MinDistance))
			{
				DrawPath(*World, Path, FColor::Green);
				OutThrow.TargetPoint = TargetPoint;
				OutThrow.LaunchVelocity = Candidate.Velocity;
				OutThrow.FlightSeconds = Candidate.FlightSeconds;
				const FVector Landing = Path.PathData.IsEmpty() ? TargetPoint : Path.PathData.Last().Location;
				UE_CLOG(bLog, LogAgentWingman, Log, TEXT("Grenade planned: Target=%s Distance=%.0f Speed=%.0f Flight=%.2f Blocked=%d/%d Landing=(%s) FacingError=%.0f"),
					*GetNameSafe(&Target), FVector::Dist(Start, TargetPoint), Candidate.Velocity.Size(), Candidate.FlightSeconds, BlockedCount, Candidates.Num(),
					*Landing.ToCompactString(), FacingError);
				return true;
			}

			DrawPath(*World, Path, FColor::Red);
			++BlockedCount;
			if (!FirstBlocker)
			{
				FirstBlocker = Path.HitResult.GetActor();
			}
		}

		OutReason = Candidates.IsEmpty() ? ReasonOutOfRange : ReasonPathBlocked;
		UE_CLOG(bLog, LogAgentWingman, Log, TEXT("Grenade not planned: Reason=%s Target=%s Distance=%.0f Blocked=%d/%d FirstBlocker=%s FacingError=%.0f"),
			*OutReason, *GetNameSafe(&Target), FVector::Dist(Start, TargetPoint), BlockedCount, Candidates.Num(), *GetNameSafe(FirstBlocker), FacingError);
		return false;
	}
}
