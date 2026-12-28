// 액션 큐의 상태 전이(M3.1). 계획 하나 = 큐 하나.
// 월드·타이머·이동을 모르는 순수 로직이다(AgentWingman.Queue.* 테스트). 실제 실행은 UAIAgentActionComponent가 한다.
// 단계마다 일련번호를 새로 매겨, 이미 끝난 단계의 콜백·타이머가 늦게 와도 지금 단계를 끝내지 못하게 한다.

#pragma once

#include "CoreMinimal.h"
#include "UObject/WeakObjectPtrTemplates.h"

class AActor;
class AController;
struct FAIAgentPlan;

namespace AgentWingman::WorldContext
{
	struct FEntry;
}

namespace AgentWingman::Queue
{
	/** 실행할 단계 하나. 대상은 명령 시점 컨텍스트에서 풀어 넣는다. */
	struct FStep
	{
		FString Action;
		/** 비어 있으면 대상이 없는 단계. */
		FString TargetId;
		TWeakObjectPtr<AActor> Target;
		/** FollowTarget만: 따라갈 플레이어의 컨트롤러. 플레이어가 리스폰하면 여기서 새 폰을 찾는다(M3.8). */
		TWeakObjectPtr<AController> FollowController;
		FString AbilityId;
		/** 0이면 지정하지 않음. */
		float DurationSeconds = 0.f;
	};

	/** 단계가 지금 하는 일(상태 표시용 알림). */
	enum class EStepPhase : uint8
	{
		Started,
		/** 자리를 지키기 시작함(HoldPosition). */
		Holding,
		/** FollowTarget: 출발함 / 섬. 여러 번 번갈아 온다. */
		FollowMoving,
		FollowStanding,
		/** CastAbility: 던질 수 있는 곳으로 다가감. 다시 조준하면 Started가 온다. */
		Approaching,
	};

	/** 큐가 끝난 이유. */
	enum class EQueueResult : uint8
	{
		None,
		/** 모든 단계 성공. */
		Success,
		/** 단계 하나가 실패해 남은 단계를 버림. */
		Failed,
		/** 새 계획이 시작돼 교체됨. */
		Replaced,
		/** 월드 종료. */
		Cancelled,
		/** 동료 사망. */
		WingmanDied,
	};

	AGENTWINGMANRUNTIME_API const TCHAR* LexToString(EQueueResult Result);

	/** 단계를 끝낸 뒤 큐의 상태. */
	enum class EAfterStep : uint8
	{
		/** 지금 단계가 아니다(늦은 콜백). 아무것도 바뀌지 않았다. */
		Ignored,
		/** 다음 단계가 남았다. */
		HasNext,
		/** 큐가 끝났다. GetResult()로 이유를 본다. */
		Finished,
	};

	/** 자리를 잡은 채 끝난 마지막 HoldPosition의 결과. 큐는 성공으로 끝나고 새 명령까지 방어 BT가 자리를 지킨다(M3.2). */
	inline const TCHAR* const HoldingResult = TEXT("Holding");

	/**
	 * 검증을 통과한 계획을 큐 단계로 바꾼다. 대상은 명령 시점 컨텍스트로 푼다.
	 * HoldPosition의 대상이 동료 자신이면 대상을 비운다(= 지금 자리).
	 */
	AGENTWINGMANRUNTIME_API TArray<FStep> BuildSteps(const TArray<AgentWingman::WorldContext::FEntry>& Entries, const FAIAgentPlan& Plan);

	/** 새 명령이 올 때까지 스스로 끝나지 않는 따라가기인지(M3.8). 큐는 Replaced·WingmanDied 등으로 끝난다. */
	AGENTWINGMANRUNTIME_API bool IsFollowStep(const FStep& Step);

	/** 이동이 필요한 단계인지: MoveToTarget, 또는 대상이 있는 HoldPosition(먼저 그 자리로 간다). FollowTarget은 이동을 따로 다루므로 false. */
	AGENTWINGMANRUNTIME_API bool StepNeedsMove(const FStep& Step);

	/** 단계 결과가 성공인지: Success, AlreadyAtGoal, Holding. */
	AGENTWINGMANRUNTIME_API bool IsStepSuccess(const FString& StepResult);

	/** 단계를 시작해도 되는지: 대상이 없는 단계거나, 대상이 지금도 쓸 수 있다. FollowTarget은 플레이어가 죽어 있어도 컨트롤러만 있으면 된다. */
	AGENTWINGMANRUNTIME_API bool IsStepTargetUsable(const FStep& Step);

	/**
	 * 단계의 최대 시간(초). 이동은 MoveMaxSeconds, CastAbility는 허용 목록의 값(AIAgentAbilities, 다가가는 시간은 따로 GrenadeApproachSeconds).
	 * 지금 자리를 지키는 단계는 0 = 제한 없음(지키는 시간은 DurationSeconds가 정한다). FollowTarget도 0.
	 * @param DebugOverrideSeconds 0보다 크면 제한이 있는 모든 단계에 이 값을 쓴다(AgentWingman.Debug.StepMaxSeconds).
	 */
	AGENTWINGMANRUNTIME_API float ResolveStepMaxSeconds(const FStep& Step, float MoveMaxSeconds, float DebugOverrideSeconds);

	class FActionQueue
	{
	public:
		/** 큐를 시작한다. 이미 진행 중이거나(먼저 Abort) 단계가 없으면 false. */
		AGENTWINGMANRUNTIME_API bool Start(int32 InRequestId, TArray<FStep> InSteps);

		/** 다음 단계를 진행 중으로 바꾼다. @return 단계 일련번호. 시작할 수 없으면(끝남, 단계 진행 중) 0. */
		AGENTWINGMANRUNTIME_API uint32 BeginNextStep();

		/** 진행 중 단계를 끝낸다. 실패 결과면 남은 단계를 버리고 큐를 Failed로 끝낸다. */
		AGENTWINGMANRUNTIME_API EAfterStep FinishStep(uint32 Serial, const FString& StepResult);

		/** 단계 진행 여부와 관계없이 큐를 끝낸다. @return 진행 중인 큐가 있었으면 true. */
		AGENTWINGMANRUNTIME_API bool Abort(EQueueResult InResult);

		/** 큐가 진행 중인지(단계 사이 포함). */
		bool IsActive() const { return bActive; }
		/** 단계가 진행 중인지. */
		bool IsStepRunning() const { return bActive && CurrentSerial != 0; }
		bool IsCurrentStep(uint32 Serial) const { return Serial != 0 && bActive && Serial == CurrentSerial; }
		uint32 GetCurrentSerial() const { return CurrentSerial; }

		/** 아래 값은 큐가 끝난 뒤에도 다음 Start까지 남는다(종료 로그용). */
		int32 GetRequestId() const { return RequestId; }
		int32 GetStepCount() const { return Steps.Num(); }
		/** 마지막으로 시작한 단계 뒤에 남은 단계가 있는지. */
		bool HasStepAfterCurrent() const { return Steps.IsValidIndex(StepIndex + 1); }
		/** 마지막으로 시작한 단계 번호(1부터). 아직 없으면 0. */
		int32 GetStepNumber() const { return StepIndex + 1; }
		/** 마지막으로 시작한 단계. 아직 없으면 nullptr. */
		const FStep* GetCurrentStep() const { return Steps.IsValidIndex(StepIndex) ? &Steps[StepIndex] : nullptr; }
		EQueueResult GetResult() const { return Result; }

	private:
		void Finish(EQueueResult InResult);

		TArray<FStep> Steps;
		int32 RequestId = 0;
		int32 StepIndex = INDEX_NONE;
		bool bActive = false;
		/** 진행 중 단계의 번호. 단계 사이나 끝난 뒤에는 0. */
		uint32 CurrentSerial = 0;
		/** 큐가 바뀌어도 되돌리지 않는다(이전 큐의 늦은 콜백 구분). */
		uint32 LastSerial = 0;
		EQueueResult Result = EQueueResult::None;
	};
}
