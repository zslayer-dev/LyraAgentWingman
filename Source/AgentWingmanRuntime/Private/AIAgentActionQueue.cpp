#include "AIAgentActionQueue.h"

#include "AIAgentAbilities.h"
#include "AIAgentPlanTypes.h"
#include "AIAgentWorldContext.h"
#include "GameFramework/Controller.h"
#include "GameFramework/Pawn.h"

namespace AgentWingman::Queue
{
	const TCHAR* LexToString(EQueueResult Result)
	{
		switch (Result)
		{
		case EQueueResult::None: return TEXT("None");
		case EQueueResult::Success: return TEXT("Success");
		case EQueueResult::Failed: return TEXT("Failed");
		case EQueueResult::Replaced: return TEXT("Replaced");
		case EQueueResult::Cancelled: return TEXT("Cancelled");
		case EQueueResult::WingmanDied: return TEXT("WingmanDied");
		}
		return TEXT("Unknown");
	}

	TArray<FStep> BuildSteps(const TArray<AgentWingman::WorldContext::FEntry>& Entries, const FAIAgentPlan& Plan)
	{
		using namespace AgentWingman::WorldContext;

		TArray<FStep> Steps;
		Steps.Reserve(Plan.Steps.Num());
		for (const FAIAgentPlanStep& PlanStep : Plan.Steps)
		{
			FStep& Step = Steps.AddDefaulted_GetRef();
			Step.Action = PlanStep.Action;
			Step.AbilityId = PlanStep.AbilityId;
			Step.DurationSeconds = PlanStep.DurationSeconds;

			const FEntry* Entry = FindEntry(Entries, PlanStep.TargetId);
			if (Entry && Entry->Kind == KindWingman && PlanStep.Action.Equals(HoldPositionAction, ESearchCase::CaseSensitive))
			{
				continue;
			}
			Step.TargetId = PlanStep.TargetId;
			if (Entry)
			{
				Step.Target = Entry->Actor;
			}
			if (IsFollowStep(Step))
			{
				// 앞 단계를 하는 동안 플레이어가 죽을 수 있으므로 살아 있는 지금 컨트롤러를 잡아 둔다.
				const APawn* TargetPawn = Cast<APawn>(Step.Target.Get());
				Step.FollowController = TargetPawn ? TargetPawn->GetController() : nullptr;
			}
		}
		return Steps;
	}

	bool IsFollowStep(const FStep& Step)
	{
		return Step.Action.Equals(AgentWingman::WorldContext::FollowTargetAction, ESearchCase::CaseSensitive);
	}

	bool StepNeedsMove(const FStep& Step)
	{
		using namespace AgentWingman::WorldContext;

		return Step.Action.Equals(MoveToTargetAction, ESearchCase::CaseSensitive)
			|| (Step.Action.Equals(HoldPositionAction, ESearchCase::CaseSensitive) && !Step.TargetId.IsEmpty());
	}

	bool IsStepSuccess(const FString& StepResult)
	{
		return StepResult.Equals(TEXT("Success"), ESearchCase::CaseSensitive)
			|| StepResult.Equals(TEXT("AlreadyAtGoal"), ESearchCase::CaseSensitive)
			|| StepResult.Equals(HoldingResult, ESearchCase::CaseSensitive);
	}

	bool IsStepTargetUsable(const FStep& Step)
	{
		if (IsFollowStep(Step))
		{
			return Step.FollowController.IsValid();
		}
		return Step.TargetId.IsEmpty() || AgentWingman::WorldContext::IsActorUsableTarget(Step.Target.Get());
	}

	float ResolveStepMaxSeconds(const FStep& Step, float MoveMaxSeconds, float DebugOverrideSeconds)
	{
		float MaxSeconds = MoveMaxSeconds;
		if (Step.Action.Equals(AgentWingman::WorldContext::CastAbilityAction, ESearchCase::CaseSensitive))
		{
			const AgentWingman::Abilities::FAbilityRule* Rule = AgentWingman::Abilities::FindRule(Step.AbilityId);
			MaxSeconds = Rule ? Rule->MaxSeconds : 0.f;
		}
		else if (!StepNeedsMove(Step))
		{
			return 0.f;
		}
		return DebugOverrideSeconds > 0.f ? DebugOverrideSeconds : FMath::Max(MaxSeconds, 0.f);
	}

	bool FActionQueue::Start(int32 InRequestId, TArray<FStep> InSteps)
	{
		if (bActive || InSteps.IsEmpty())
		{
			return false;
		}

		Steps = MoveTemp(InSteps);
		RequestId = InRequestId;
		StepIndex = INDEX_NONE;
		CurrentSerial = 0;
		Result = EQueueResult::None;
		bActive = true;
		return true;
	}

	uint32 FActionQueue::BeginNextStep()
	{
		if (!bActive || CurrentSerial != 0 || !Steps.IsValidIndex(StepIndex + 1))
		{
			return 0;
		}

		++StepIndex;
		CurrentSerial = ++LastSerial;
		return CurrentSerial;
	}

	EAfterStep FActionQueue::FinishStep(uint32 Serial, const FString& StepResult)
	{
		if (!IsCurrentStep(Serial))
		{
			return EAfterStep::Ignored;
		}

		CurrentSerial = 0;
		if (!IsStepSuccess(StepResult))
		{
			Finish(EQueueResult::Failed);
			return EAfterStep::Finished;
		}
		if (!Steps.IsValidIndex(StepIndex + 1))
		{
			Finish(EQueueResult::Success);
			return EAfterStep::Finished;
		}
		return EAfterStep::HasNext;
	}

	bool FActionQueue::Abort(EQueueResult InResult)
	{
		if (!bActive)
		{
			return false;
		}
		Finish(InResult);
		return true;
	}

	void FActionQueue::Finish(EQueueResult InResult)
	{
		bActive = false;
		CurrentSerial = 0;
		Result = InResult;
	}
}
