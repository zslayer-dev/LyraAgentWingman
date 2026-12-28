// 수류탄 탄도와 경로 검사(M3.3).
// 발사 속도 후보는 월드 없이 계산하고(AgentWingman.Grenade.* 테스트), 월드에서는 낮은 궤적부터 막히지 않는 첫 후보를 고른다.
// 고른 발사 속도는 UGA_AgentGrenade가 그대로 쓴다. 어빌리티가 다시 계산하면 막히는 낮은 궤적을 고를 수 있다.

#pragma once

#include "CoreMinimal.h"

class AActor;
class APawn;

namespace AgentWingman::Grenade
{
	/** 실패 이유. */
	inline const TCHAR* const ReasonOutOfRange = TEXT("OutOfRange");
	inline const TCHAR* const ReasonTooClose = TEXT("TooClose");
	inline const TCHAR* const ReasonPathBlocked = TEXT("PathBlocked");

	struct FBallisticLimits
	{
		/** 발사 속도 상한(cm/s). */
		double MaxSpeed = 2500.0;
		/** 목표에 닿아야 하는 시간의 상한(초). 신관 시간에서 여유를 뺀 값. */
		double MaxFlightSeconds = 1.8;
		/** 중력 가속도(cm/s^2, 아래가 음수). */
		double GravityZ = -980.0;
		/** 비행 시간 후보 간격(초). */
		double StepSeconds = 0.1;
	};

	struct FLaunchCandidate
	{
		FVector Velocity = FVector::ZeroVector;
		double FlightSeconds = 0.0;
	};

	/** 목표점을 지나는 발사 속도 후보. 비행 시간이 짧은 것(낮은 궤적)부터. 속도 상한을 넘는 것은 뺀다. 비면 사거리 밖. */
	TArray<FLaunchCandidate> BuildLaunchCandidates(const FVector& Start, const FVector& Target, const FBallisticLimits& Limits);

	/** 유한하고, 0이 아니고, 상한을 넘지 않는 발사 속도인지. */
	bool IsLaunchVelocityUsable(const FVector& Velocity, double MaxSpeed);

	/** 경로 검사를 통과한 투척 하나. */
	struct FThrow
	{
		FVector TargetPoint = FVector::ZeroVector;
		FVector LaunchVelocity = FVector::ZeroVector;
		double FlightSeconds = 0.0;
	};

	/** 스폰 위치. GA_Grenade와 같다: 캐릭터 + 전방 5 + 위 25(핀 연결). */
	FVector GetSpawnLocation(const AActor& Thrower);

	/**
	 * 설정값과 월드로 투척을 정한다.
	 * @return 찾았으면 true. 아니면 OutReason = TooClose(던지면 동료도 폭발에 휘말림), OutOfRange(닿는 후보 없음) 또는 PathBlocked(후보가 모두 막힘).
	 */
	bool FindThrow(const APawn& Thrower, const AActor& Target, FThrow& OutThrow, FString& OutReason, bool bLog = true);
}
