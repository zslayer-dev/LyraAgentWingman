#include "AIAgentRules.h"

#include "AIAgentRecording.h"
#include "AIAgentWorldContext.h"
#include "HAL/IConsoleManager.h"

static TAutoConsoleVariable<bool> CVarAgentWingmanRules(
	TEXT("AgentWingman.Rules"),
	true,
	TEXT("1이면 자주 쓰는 명령(\"따라와\", \"따라다녀\", \"1번 거점으로 가\", \"여기 지켜\", \"멈춰\"와 같은 뜻의 영어)을 LLM 없이 규칙으로 바로 처리한다(Provider=Rule)."));

namespace AgentWingman::Rules
{
	/** 규칙이 만드는 행동 하나. */
	enum class ERuleAction : uint8
	{
		/** 플레이어에게 간다. */
		ComeToPlayer,
		/** 새 명령까지 플레이어를 계속 따라다닌다(M3.8). */
		FollowPlayer,
		/** 플레이어가 있는 곳으로 가서 지킨다. LLM 지시문의 'here'와 같은 뜻(P1). */
		HoldAtPlayer,
		/** 지금 자리에 멈춰 지킨다. 응답을 기다리는 앞 명령도 버린다. */
		Stop,
	};

	/** 규칙 하나. Phrase는 정규화된 형태(소문자, 공백 하나)로 적는다. */
	struct FRule
	{
		const TCHAR* Phrase;
		ERuleAction Action;
		const TCHAR* Reply;
	};

	// 표는 코드 상수(ini·데이터 에셋으로 뺄지는 M4·M8에서 정한다).
	static const FRule RuleTable[] =
	{
		{ TEXT("따라와"), ERuleAction::ComeToPlayer, TEXT("지금 갈게.") },
		{ TEXT("따라 와"), ERuleAction::ComeToPlayer, TEXT("지금 갈게.") },
		{ TEXT("나를 따라와"), ERuleAction::ComeToPlayer, TEXT("지금 갈게.") },
		{ TEXT("이리 와"), ERuleAction::ComeToPlayer, TEXT("지금 갈게.") },
		{ TEXT("이리와"), ERuleAction::ComeToPlayer, TEXT("지금 갈게.") },
		{ TEXT("come here"), ERuleAction::ComeToPlayer, TEXT("On my way.") },

		// "따라와"는 한 번 오기, "follow me"는 계속 따라다니기다(2026-12-27 사용자 결정).
		{ TEXT("따라다녀"), ERuleAction::FollowPlayer, TEXT("계속 따라갈게.") },
		{ TEXT("나를 따라다녀"), ERuleAction::FollowPlayer, TEXT("계속 따라갈게.") },
		{ TEXT("날 따라다녀"), ERuleAction::FollowPlayer, TEXT("계속 따라갈게.") },
		{ TEXT("나 따라다녀"), ERuleAction::FollowPlayer, TEXT("계속 따라갈게.") },
		{ TEXT("따라다녀 줘"), ERuleAction::FollowPlayer, TEXT("계속 따라갈게.") },
		{ TEXT("따라다녀줘"), ERuleAction::FollowPlayer, TEXT("계속 따라갈게.") },
		{ TEXT("계속 따라와"), ERuleAction::FollowPlayer, TEXT("계속 따라갈게.") },
		{ TEXT("follow me"), ERuleAction::FollowPlayer, TEXT("Right behind you.") },
		{ TEXT("keep following me"), ERuleAction::FollowPlayer, TEXT("Right behind you.") },

		{ TEXT("여기 지켜"), ERuleAction::HoldAtPlayer, TEXT("거기로 가서 지킬게.") },
		{ TEXT("여기 지켜 줘"), ERuleAction::HoldAtPlayer, TEXT("거기로 가서 지킬게.") },
		{ TEXT("여기 지켜줘"), ERuleAction::HoldAtPlayer, TEXT("거기로 가서 지킬게.") },
		{ TEXT("hold here"), ERuleAction::HoldAtPlayer, TEXT("I'll hold there.") },
		{ TEXT("defend here"), ERuleAction::HoldAtPlayer, TEXT("I'll hold there.") },

		// 멈춤은 급할 때 쓰므로 느낌표가 붙은 것도 넣는다.
		{ TEXT("멈춰"), ERuleAction::Stop, TEXT("멈출게.") },
		{ TEXT("멈춰!"), ERuleAction::Stop, TEXT("멈출게.") },
		{ TEXT("멈춰 줘"), ERuleAction::Stop, TEXT("멈출게.") },
		{ TEXT("멈춰줘"), ERuleAction::Stop, TEXT("멈출게.") },
		{ TEXT("stop"), ERuleAction::Stop, TEXT("Stopping.") },
		{ TEXT("stop!"), ERuleAction::Stop, TEXT("Stopping.") },
	};

	/** 거점 번호가 들어가는 규칙. {N}이 1~ControlPointRuleCount로 바뀐다. */
	struct FControlPointRule
	{
		const TCHAR* Phrase;
		const TCHAR* Reply;
	};

	static const FControlPointRule ControlPointRuleTable[] =
	{
		{ TEXT("{N}번 거점으로 가"), TEXT("{N}번 거점으로 갈게.") },
		{ TEXT("{N}번 거점으로 가 줘"), TEXT("{N}번 거점으로 갈게.") },
		{ TEXT("{N}번 거점으로 가줘"), TEXT("{N}번 거점으로 갈게.") },
		{ TEXT("go to point {N}"), TEXT("Heading to point {N}.") },
		{ TEXT("move to point {N}"), TEXT("Heading to point {N}.") },
	};

	// 컨텍스트의 CP_1~CP_3. 맵에 그 거점이 없으면 실행 전 검증이 UnknownTarget으로 거절한다.
	static constexpr int32 ControlPointRuleCount = 3;

	static FAIAgentPlan MakeRulePlan(const TCHAR* Action, const FString& TargetId, const FString& Reply)
	{
		FAIAgentPlanStep Step;
		Step.Action = Action;
		Step.TargetId = TargetId;

		FAIAgentPlan Plan;
		Plan.Reply = Reply;
		Plan.Steps.Add(MoveTemp(Step));
		return Plan;
	}

	bool IsEnabled()
	{
		return CVarAgentWingmanRules.GetValueOnGameThread();
	}

	bool TryMatch(const FString& CommandText, FAIAgentPlan& OutPlan, bool* bOutStop)
	{
		using namespace AgentWingman::WorldContext;

		if (bOutStop)
		{
			*bOutStop = false;
		}

		const FString Normalized = AgentWingman::Recording::NormalizeCommand(CommandText);
		for (const FRule& Rule : RuleTable)
		{
			if (Normalized.Equals(Rule.Phrase, ESearchCase::CaseSensitive))
			{
				const TCHAR* const Action = Rule.Action == ERuleAction::ComeToPlayer ? MoveToTargetAction
					: Rule.Action == ERuleAction::FollowPlayer ? FollowTargetAction : HoldPositionAction;
				OutPlan = MakeRulePlan(Action, Rule.Action == ERuleAction::Stop ? FString() : FString(TEXT("P1")), Rule.Reply);
				if (bOutStop)
				{
					*bOutStop = Rule.Action == ERuleAction::Stop;
				}
				return true;
			}
		}

		for (int32 Number = 1; Number <= ControlPointRuleCount; ++Number)
		{
			const FString NumberText = FString::FromInt(Number);
			for (const FControlPointRule& Rule : ControlPointRuleTable)
			{
				if (Normalized.Equals(FString(Rule.Phrase).Replace(TEXT("{N}"), *NumberText), ESearchCase::CaseSensitive))
				{
					OutPlan = MakeRulePlan(MoveToTargetAction, TEXT("CP_") + NumberText, FString(Rule.Reply).Replace(TEXT("{N}"), *NumberText));
					return true;
				}
			}
		}
		return false;
	}

	/** 한글 음절을 자음·모음으로 푼다. 공백은 뺀다. 한글 음절이 아닌 글자가 있으면 false. */
	static bool SplitJamo(const FString& Text, TArray<int32>& OutJamo)
	{
		// 첫소리 ㄱㄲㅋ, ㄷㄸㅌ, ㅂㅃㅍ, ㅅㅆ, ㅈㅉㅊ는 인식기가 자주 바꿔 듣는다("더라와"). 같은 소리로 본다.
		//                                      ㄱ ㄲ ㄴ ㄷ ㄸ ㄹ ㅁ ㅂ ㅃ ㅅ ㅆ ㅇ  ㅈ  ㅉ  ㅊ  ㅋ ㅌ ㅍ ㅎ
		static constexpr int32 SameSound[19] = { 0, 0, 2, 3, 3, 5, 6, 7, 7, 9, 9, 11, 12, 12, 12, 0, 3, 7, 18 };

		for (const TCHAR Char : Text)
		{
			if (Char == TEXT(' '))
			{
				continue;
			}
			const int32 Index = static_cast<int32>(Char) - 0xAC00;
			if (Index < 0 || Index > 0xD7A3 - 0xAC00)
			{
				return false;
			}
			// 첫소리 19, 가운뎃소리 21, 끝소리 28(0은 없음). 자리마다 다른 값으로 둔다.
			OutJamo.Add(SameSound[Index / 588]);
			OutJamo.Add(100 + Index % 588 / 28);
			if (Index % 28 != 0)
			{
				OutJamo.Add(200 + Index % 28);
			}
		}
		return OutJamo.Num() > 0;
	}

	/** 하나를 바꾸거나 넣거나 빼서 같아지는지(이미 같아도 true). */
	static bool IsWithinOneEdit(const TArray<int32>& A, const TArray<int32>& B)
	{
		int32 Head = 0;
		while (Head < A.Num() && Head < B.Num() && A[Head] == B[Head])
		{
			++Head;
		}
		int32 Tail = 0;
		while (Tail < A.Num() - Head && Tail < B.Num() - Head && A[A.Num() - 1 - Tail] == B[B.Num() - 1 - Tail])
		{
			++Tail;
		}
		return FMath::Max(A.Num(), B.Num()) - Head - Tail <= 1;
	}

	FString FindSimilarPhrase(const FString& Text)
	{
		TArray<int32> TextJamo;
		if (!SplitJamo(Text, TextJamo))
		{
			return FString();
		}

		const FRule* Found = nullptr;
		for (const FRule& Rule : RuleTable)
		{
			TArray<int32> RuleJamo;
			if (SplitJamo(Rule.Phrase, RuleJamo) && IsWithinOneEdit(TextJamo, RuleJamo))
			{
				if (Found && Found->Action != Rule.Action)
				{
					return FString();
				}
				Found = Found ? Found : &Rule;
			}
		}
		return Found ? FString(Found->Phrase) : FString();
	}

	bool IsSuperseded(int32 RequestId, int32 LastPlanRequestId)
	{
		return RequestId < LastPlanRequestId;
	}
}
