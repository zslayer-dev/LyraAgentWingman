// M3.3 자동화 테스트: AgentWingman.Grenade.*
// 월드 없이 발사 속도 후보만 본다: 평지·위·아래 목표, 사거리 밖, 속도·시간 제한, 순서, 적분 오차, 잘못된 값.
// 경로 검사, 실제 투사체, 폭발 위치는 AgentWingman.PIE.Grenade*에서 본다. 튕김은 계산하지 않는다.

#include "AIAgentGrenadeThrow.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace AgentWingman::GrenadeTests
{
	using namespace AgentWingman::Grenade;

	/** 투사체 이동과 같은 방식(프레임마다 속도 적분)으로 비행 시간만큼 옮긴 위치. */
	FVector IntegrateGrenade(const FVector& Start, const FLaunchCandidate& Candidate, double GravityZ, double FrameSeconds)
	{
		FVector Location = Start;
		FVector Velocity = Candidate.Velocity;
		double Remaining = Candidate.FlightSeconds;
		while (Remaining > UE_DOUBLE_SMALL_NUMBER)
		{
			const double Step = FMath::Min(Remaining, FrameSeconds);
			const FVector NewVelocity = Velocity + FVector(0.0, 0.0, GravityZ * Step);
			Location += (Velocity + NewVelocity) * (0.5 * Step);
			Velocity = NewVelocity;
			Remaining -= Step;
		}
		return Location;
	}
}

// 평지·위·아래 목표: 후보마다 제한을 지키고, 적분하면 목표에 닿고, 낮은 궤적부터 나온다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentGrenadeCandidatesTest, "AgentWingman.Grenade.Candidates",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentGrenadeCandidatesTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::GrenadeTests;

	const FBallisticLimits Limits;
	const FVector Start(100.0, -200.0, 115.0);
	const TArray<TPair<const TCHAR*, FVector>> Offsets = {
		{ TEXT("flat 10m"), FVector(1000.0, 0.0, -100.0) },
		{ TEXT("flat 25m diagonal"), FVector(-1500.0, 2000.0, -100.0) },
		{ TEXT("5m above"), FVector(1200.0, 300.0, 500.0) },
		{ TEXT("8m below"), FVector(0.0, -1500.0, -800.0) },
		{ TEXT("near max range"), FVector(4150.0, 0.0, -100.0) },
	};
	for (const TPair<const TCHAR*, FVector>& Offset : Offsets)
	{
		const FVector Target = Start + Offset.Value;
		const TArray<FLaunchCandidate> Candidates = BuildLaunchCandidates(Start, Target, Limits);
		if (!TestTrue(FString::Printf(TEXT("%s: has candidates"), Offset.Key), Candidates.Num() > 0))
		{
			continue;
		}

		double LastFlight = 0.0;
		double LastPitch = -90.0;
		for (const FLaunchCandidate& Candidate : Candidates)
		{
			const FString Label = FString::Printf(TEXT("%s t=%.2f speed=%.0f"), Offset.Key, Candidate.FlightSeconds, Candidate.Velocity.Size());
			TestTrue(Label + TEXT(": speed limit"), Candidate.Velocity.Size() <= Limits.MaxSpeed + 0.01);
			TestTrue(Label + TEXT(": flight limit"), Candidate.FlightSeconds <= Limits.MaxFlightSeconds + UE_DOUBLE_SMALL_NUMBER);
			TestTrue(Label + TEXT(": shorter flight first"), Candidate.FlightSeconds > LastFlight);
			TestTrue(Label + TEXT(": lower arc first"), Candidate.Velocity.Rotation().Pitch > LastPitch);
			const double Error = FVector::Dist(IntegrateGrenade(Start, Candidate, Limits.GravityZ, 1.0 / 30.0), Target);
			TestTrue(FString::Printf(TEXT("%s: integrated error %.3fcm"), *Label, Error), Error < 0.1);
			LastFlight = Candidate.FlightSeconds;
			LastPitch = Candidate.Velocity.Rotation().Pitch;
		}
		TestTrue(FString::Printf(TEXT("%s: last candidate uses the full time"), Offset.Key), FMath::IsNearlyEqual(LastFlight, Limits.MaxFlightSeconds, 0.001));
	}
	return true;
}

// 사거리 밖과 제한 값: 후보가 비어야 한다. 상한 시간이 간격으로 나누어떨어지지 않아도 마지막 후보는 상한이다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentGrenadeLimitsTest, "AgentWingman.Grenade.Limits",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentGrenadeLimitsTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::GrenadeTests;

	const FVector Start(0.0, 0.0, 115.0);
	FBallisticLimits Limits;
	TestEqual(TEXT("45m is out of range"), BuildLaunchCandidates(Start, Start + FVector(4500.0, 0.0, -100.0), Limits).Num(), 0);
	TestEqual(TEXT("35m above is out of range"), BuildLaunchCandidates(Start, Start + FVector(500.0, 0.0, 3500.0), Limits).Num(), 0);
	TestEqual(TEXT("NaN target"), BuildLaunchCandidates(Start, FVector(NAN, 0.0, 0.0), Limits).Num(), 0);

	Limits.MaxFlightSeconds = 0.0;
	TestEqual(TEXT("no flight time"), BuildLaunchCandidates(Start, Start + FVector(1000.0, 0.0, 0.0), Limits).Num(), 0);

	Limits.MaxFlightSeconds = 1.75;
	const TArray<FLaunchCandidate> Uneven = BuildLaunchCandidates(Start, Start + FVector(1000.0, 0.0, 0.0), Limits);
	TestTrue(TEXT("uneven limit is the last candidate"), Uneven.Num() > 0 && FMath::IsNearlyEqual(Uneven.Last().FlightSeconds, 1.75, 0.001));

	Limits = FBallisticLimits();
	Limits.MaxSpeed = 500.0;
	TestEqual(TEXT("slow throw cannot reach 15m"), BuildLaunchCandidates(Start, Start + FVector(1500.0, 0.0, -100.0), Limits).Num(), 0);
	return true;
}

// 어빌리티가 커밋 전에 거르는 값.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentGrenadeVelocityCheckTest, "AgentWingman.Grenade.VelocityCheck",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentGrenadeVelocityCheckTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::Grenade;

	TestTrue(TEXT("max speed is allowed"), IsLaunchVelocityUsable(FVector(2500.0, 0.0, 0.0), 2500.0));
	TestFalse(TEXT("over max speed"), IsLaunchVelocityUsable(FVector(2500.0, 100.0, 0.0), 2500.0));
	TestFalse(TEXT("zero"), IsLaunchVelocityUsable(FVector::ZeroVector, 2500.0));
	TestFalse(TEXT("NaN"), IsLaunchVelocityUsable(FVector(100.0, NAN, 0.0), 2500.0));
	TestFalse(TEXT("infinite"), IsLaunchVelocityUsable(FVector(0.0, 0.0, INFINITY), 2500.0));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
