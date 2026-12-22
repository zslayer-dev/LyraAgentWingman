// 최소 월드 컨텍스트(M2.2, 확장은 M5).
// 서버가 명령마다 짧은 ID -> 액터 약참조 맵을 만들고, 같은 맵으로 LLM이 낸 대상 ID를 검증한다.
// M2 항목: P1(명령한 플레이어 폰), W1(동료 폰), CP_1~3(거점, 액터 이름순).
// 월드에 기대지 않는 부분(JSON, 해시, 정렬, 검증 분기, 단계 고르기)은 순수 함수로 두고 AgentWingman.Context.* 테스트로 본다.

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

	/** M2가 실행하는 유일한 행동. */
	inline const TCHAR* const MoveToTargetAction = TEXT("MoveToTarget");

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
	 * MoveToTarget의 대상이 동료 자신(KindWingman)이면 거부한다(제자리 AlreadyAtGoal로 끝나는 것을 막는다).
	 * @return 통과하면 true. 실패하면 OutReason = "UnknownTarget:<id>", "TargetIsSelf:<id>", "TargetInvalid:<id>" 중 하나(첫 실패).
	 */
	AGENTWINGMANRUNTIME_API bool ValidatePlanTargets(const TArray<FEntry>& Entries, const FAIAgentPlan& Plan, FString& OutReason);

	/** M2 단계 처리: 첫 MoveToTarget 하나만 실행하고 나머지는 건너뛴다(큐는 M3). */
	struct FStepSelection
	{
		/** 실행할 단계 인덱스. 없으면 INDEX_NONE(-> Reason=NoSupportedStep). */
		int32 ExecuteIndex = INDEX_NONE;
		/** 건너뛸 단계의 행동 이름(계획 순서). */
		TArray<FString> SkippedActions;
	};

	AGENTWINGMANRUNTIME_API FStepSelection SelectSteps(const FAIAgentPlan& Plan);
}
