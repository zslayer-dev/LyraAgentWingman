// CastAbility가 쓸 수 있는 어빌리티의 허용 목록(M3.4).
// 항목이 하나뿐이라 Data Asset이 아니라 코드 표에 둔다. 표에 없는 ID는 실행 전에 계획 전체를 거절한다(ValidatePlanForExecution).

#pragma once

#include "CoreMinimal.h"

namespace AgentWingman::Abilities
{
	struct FAbilityRule
	{
		/** 계획의 abilityId와 대소문자까지 같아야 한다. */
		const TCHAR* Id;
		bool bRequiresTarget;
		/** 조준부터 발동까지의 최대 시간(초). 넘으면 Timeout. */
		float MaxSeconds;
		/** 몸통 Yaw가 대상 방향과 이만큼 안에 들면 조준이 끝난 것으로 본다(도). */
		float AimToleranceDegrees;
	};

	/** 허용된 어빌리티면 규칙, 아니면 nullptr. */
	const FAbilityRule* FindRule(const FString& AbilityId);
}
