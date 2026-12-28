// 최소 월드 컨텍스트(M2.2, 확장은 M5).
// 서버가 명령마다 짧은 ID -> 액터 약참조 맵을 만들고, 같은 맵으로 LLM이 낸 대상 ID를 검증한다.
// M2 항목: P1(명령한 플레이어 폰), W1(동료 폰), CP_1~3(거점, 액터 이름순). M3.2: E1~E3(살아 있는 적, 가까운 순).
// 월드에 기대지 않는 부분(JSON, 해시, 정렬, 검증 분기)은 순수 함수로 두고 AgentWingman.Context.* 테스트로 본다.

#pragma once

#include "CoreMinimal.h"
#include "AIAgentPlanTypes.h"
#include "UObject/WeakObjectPtrTemplates.h"

class AActor;

namespace AgentWingman::WorldContext
{
	/** 종류 문자열(컨텍스트 JSON의 kind, 해시 재료). */
	inline const TCHAR* const KindPlayer = TEXT("Player");
	inline const TCHAR* const KindWingman = TEXT("Wingman");
	inline const TCHAR* const KindControlPoint = TEXT("ControlPoint");
	inline const TCHAR* const KindEnemy = TEXT("Enemy");

	/** 컨텍스트에 넣는 적의 최대 수(M3 결정). */
	inline constexpr int32 MaxEnemyEntries = 3;

	/** 행동 이름. */
	inline const TCHAR* const MoveToTargetAction = TEXT("MoveToTarget");
	inline const TCHAR* const HoldPositionAction = TEXT("HoldPosition");
	inline const TCHAR* const CastAbilityAction = TEXT("CastAbility");
	inline const TCHAR* const FollowTargetAction = TEXT("FollowTarget");

	/** 컨텍스트 항목 하나. */
	struct FEntry
	{
		FString Id;
		FString Kind;
		/** 동료와의 거리(미터). 음수면 모름(동료 폰 없음) -> JSON에서 뺀다. */
		float DistanceMeters = -1.f;
		/** 실제 액터. 검증·실행 때 다시 확인한다. */
		TWeakObjectPtr<AActor> Actor;
	};

	/** 이름순 정렬 결과: 정렬된 인덱스. 같은 이름 목록이면 항상 같은 순서(거점 번호 고정). */
	AGENTWINGMANRUNTIME_API TArray<int32> MakeNameOrder(const TArray<FString>& Names);

	/** 가까운 순 인덱스, 최대 MaxCount개. 거리가 같으면 원래 순서. */
	AGENTWINGMANRUNTIME_API TArray<int32> MakeNearestOrder(const TArray<double>& Distances, int32 MaxCount);

	/** 짧은 JSON: {"entities":[{"id":"P1","kind":"Player","distanceM":12.3},...]}. 거리는 소수 첫째 자리. */
	AGENTWINGMANRUNTIME_API FString BuildContextJson(const TArray<FEntry>& Entries);

	/** ID·종류 집합만으로 만든 해시(정렬 후 SHA1 앞 12자리). 거리·순서가 달라도 같다(M2 결정). */
	AGENTWINGMANRUNTIME_API FString ComputeContextHash(const TArray<FEntry>& Entries);

	/** 로그용 ID 목록: "P1 W1 CP_1 CP_2 CP_3". */
	AGENTWINGMANRUNTIME_API FString DescribeIds(const TArray<FEntry>& Entries);

	/** ID로 찾는다(대소문자 구분, "컨텍스트에 쓰인 그대로"). 없으면 nullptr. */
	AGENTWINGMANRUNTIME_API const FEntry* FindEntry(const TArray<FEntry>& Entries, const FString& Id);

	/** 액터가 대상으로 쓸 수 있는지: 유효하고, 체력 컴포넌트가 있으면 IsDeadOrDying이 아님. */
	AGENTWINGMANRUNTIME_API bool IsActorUsableTarget(const AActor* Actor);

	/**
	 * 계획의 모든 단계에서 비어 있지 않은 TargetId를 검증한다.
	 * MoveToTarget과 CastAbility의 대상이 동료 자신(KindWingman)이면 거부한다(제자리 AlreadyAtGoal, 자기 발밑 투척을 막는다).
	 * @return 통과하면 true. 실패하면 OutReason = "UnknownTarget:<id>", "TargetIsSelf:<id>", "TargetInvalid:<id>" 중 하나(첫 실패).
	 */
	AGENTWINGMANRUNTIME_API bool ValidatePlanTargets(const TArray<FEntry>& Entries, const FAIAgentPlan& Plan, FString& OutReason);

	/** 실행기가 지금 실행할 수 있는 행동인지(MoveToTarget, HoldPosition, M3.4: CastAbility, M3.8: FollowTarget). */
	AGENTWINGMANRUNTIME_API bool IsActionSupported(const FString& Action);

	/**
	 * 실행 전 검증(M3.1): 지원하지 않는 행동이나 잘못된 대상이 하나라도 있으면 계획 전체를 거절한다.
	 * 일부만 실행하면 의도한 순서와 달라지기 때문이다. 단계가 없는 계획은 통과한다.
	 * HoldPosition이 마지막이 아닌데 시간이 없으면 다음 단계로 넘어갈 수 없으므로 거절한다(M3.2).
	 * CastAbility는 허용 목록(AIAgentAbilities)에 있는 ID만 받고, 대상이 필요한 어빌리티에 대상이 없으면 거절한다(M3.4).
	 * FollowTarget은 새 명령까지 끝나지 않으므로 마지막 단계만, 대상은 플레이어만 받는다(M3.8).
	 * @return 통과하면 true. 실패하면 OutReason = "UnsupportedStep:<행동>", "AbilityNotAllowed:<id>", "AbilityNeedsTarget:<id>",
	 *         "HoldNeedsDuration:steps[<i>]"(0부터), "FollowNotLast:steps[<i>]", "FollowNeedsPlayer:<id>" 또는 ValidatePlanTargets의 이유.
	 */
	AGENTWINGMANRUNTIME_API bool ValidatePlanForExecution(const TArray<FEntry>& Entries, const FAIAgentPlan& Plan, FString& OutReason);

	/**
	 * 글에 시간 표현이 있는지("10초", "잠깐", "for 10 seconds"). 한국어·영어(한자 秒·分 포함)만 안다.
	 * 넓게 본다: 숫자만으로는 시간이 아니지만("1번 거점"), "second point"처럼 애매하면 있다고 본다.
	 */
	AGENTWINGMANRUNTIME_API bool MentionsTime(const FString& Text);

	/**
	 * 마지막 HoldPosition에 모델이 멋대로 붙인 시간을 뺀다(M3.8). 명령에 시간 표현이 없을 때만. 시간이 없으면 새 명령까지 지킨다.
	 * 지시문으로 막아도 Gemini가 10번 중 10번 붙였다(M3.6). 중간 단계의 시간은 다음 단계로 넘어가는 데 필요하므로 그대로 둔다.
	 * 답이 시간을 말하고 있으면 동작과 어긋나지 않게 짧은 답으로 바꾼다.
	 * @return 뺀 시간(초). 바꾸지 않았으면 0.
	 */
	AGENTWINGMANRUNTIME_API float DropUnspokenHoldDuration(const FString& CommandText, FAIAgentPlan& InOutPlan);
}
