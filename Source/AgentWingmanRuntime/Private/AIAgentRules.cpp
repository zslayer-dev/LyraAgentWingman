#include "AIAgentRules.h"

#include "AIAgentRecording.h"
#include "AIAgentWorldContext.h"
#include "HAL/IConsoleManager.h"

static TAutoConsoleVariable<bool> CVarAgentWingmanRules(
	TEXT("AgentWingman.Rules"),
	true,
	TEXT("1이면 \"따라와\"·\"follow me\"류 명령을 LLM 없이 규칙으로 바로 처리한다(Provider=Rule)."));

namespace AgentWingman::Rules
{
	/** 규칙 하나. Phrase는 정규화된 형태(소문자, 공백 하나)로 적는다. */
	struct FRule
	{
		const TCHAR* Phrase;
		const TCHAR* Reply;
	};

	// 표는 코드 상수(ini·데이터 에셋으로 뺄지는 M4·M8에서 정한다).
	static const FRule RuleTable[] =
	{
		{ TEXT("따라와"), TEXT("지금 갈게.") },
		{ TEXT("따라 와"), TEXT("지금 갈게.") },
		{ TEXT("나를 따라와"), TEXT("지금 갈게.") },
		{ TEXT("이리 와"), TEXT("지금 갈게.") },
		{ TEXT("이리와"), TEXT("지금 갈게.") },
		{ TEXT("follow me"), TEXT("On my way.") },
		{ TEXT("come here"), TEXT("On my way.") },
	};

	bool IsEnabled()
	{
		return CVarAgentWingmanRules.GetValueOnGameThread();
	}

	bool TryMatch(const FString& CommandText, FAIAgentPlan& OutPlan)
	{
		const FString Normalized = AgentWingman::Recording::NormalizeCommand(CommandText);
		for (const FRule& Rule : RuleTable)
		{
			if (Normalized.Equals(Rule.Phrase, ESearchCase::CaseSensitive))
			{
				FAIAgentPlanStep Step;
				Step.Action = AgentWingman::WorldContext::MoveToTargetAction;
				Step.TargetId = TEXT("P1");

				OutPlan = FAIAgentPlan();
				OutPlan.Reply = Rule.Reply;
				OutPlan.Steps.Add(MoveTemp(Step));
				return true;
			}
		}
		return false;
	}

	bool IsSuperseded(int32 RequestId, int32 LastMoveRequestId)
	{
		return RequestId < LastMoveRequestId;
	}
}
