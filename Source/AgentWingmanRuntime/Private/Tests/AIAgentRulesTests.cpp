// M2.3 자동화 테스트: AgentWingman.Rules.*, AgentWingman.Metrics.*
// 규칙 일치·규칙 계획 검증·추월 판정과 측정 줄 형식. 화면 텍스트와 실제 이동은 PIE로 확인한다.

#include "AIAgentMetrics.h"
#include "AIAgentPlanParser.h"
#include "AIAgentRules.h"
#include "AIAgentWorldContext.h"
#include "Dom/JsonObject.h"
#include "GameFramework/Actor.h"
#include "Misc/AutomationTest.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace AgentWingman::RulesTests
{
	TSharedPtr<FJsonObject> ParseLine(const FString& Line)
	{
		TSharedPtr<FJsonObject> Object;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Line);
		FJsonSerializer::Deserialize(Reader, Object);
		return Object;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentRulesMatchTest, "AgentWingman.Rules.Match",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentRulesMatchTest::RunTest(const FString& Parameters)
{
	const TCHAR* const Matching[] = {
		TEXT("따라와"), TEXT("따라 와"), TEXT("나를 따라와"), TEXT("이리 와"), TEXT("이리와"), TEXT("follow me"), TEXT("come here"),
		TEXT("  Follow   ME "), TEXT("이리  와"),
		TEXT("따라다녀"), TEXT("나를 따라다녀"), TEXT("날 따라다녀"), TEXT("나 따라다녀"), TEXT("따라다녀 줘"), TEXT("따라다녀줘"), TEXT("계속 따라와"), TEXT("keep following me"),
		TEXT("1번 거점으로 가"), TEXT("2번 거점으로 가 줘"), TEXT("3번 거점으로 가줘"), TEXT("Go to point 1"), TEXT("move to point 3"),
		TEXT("여기 지켜"), TEXT("여기 지켜 줘"), TEXT("여기 지켜줘"), TEXT("hold here"), TEXT("defend here"),
		TEXT("멈춰"), TEXT("멈춰!"), TEXT("멈춰 줘"), TEXT("멈춰줘"), TEXT("STOP"), TEXT("stop!"),
	};
	for (const TCHAR* Text : Matching)
	{
		FAIAgentPlan Plan;
		TestTrue(FString::Printf(TEXT("matches: '%s'"), Text), AgentWingman::Rules::TryMatch(Text, Plan));
	}

	const TCHAR* const NotMatching[] = {
		TEXT(""), TEXT("follow"), TEXT("follow me and hold position for 10 seconds"), TEXT("go to CP_1"),
		TEXT("따라와!"), TEXT("따라오지 마"), TEXT("따라다니지 마"), TEXT("따라다녀!"), TEXT("1번 거점으로 가서 나를 따라다녀"), TEXT("don't follow me"),
		TEXT("1번 거점으로 가지 마"), TEXT("0번 거점으로 가"), TEXT("4번 거점으로 가"), TEXT("12번 거점으로 가"), TEXT("{N}번 거점으로 가"), TEXT("거점으로 가"),
		TEXT("don't go to point 1"), TEXT("go to point 4"), TEXT("1번 거점으로 가서 여기 지켜"), TEXT("여기 지키지 마"), TEXT("여기"),
		TEXT("멈추지 마"), TEXT("don't stop"), TEXT("멈춰 그리고 2번 거점으로 가"),
		// M3.5 클라우드 측정 명령(AgentWingman.Measure.*). 규칙에 걸리면 LLM을 재지 못한다.
		TEXT("2번 거점으로 가서 거기를 지켜"), TEXT("1번 거점에 갔다가 나한테 돌아와"), TEXT("여기서 10초만 기다렸다가 3번 거점으로 가"),
		TEXT("go to point 3, hold it for 10 seconds, then come back to me"), TEXT("제일 가까운 거점으로 가"),
		TEXT("이쪽으로 좀 와 줘"),
	};
	for (const TCHAR* Text : NotMatching)
	{
		FAIAgentPlan Plan;
		TestFalse(FString::Printf(TEXT("does not match: '%s'"), Text), AgentWingman::Rules::TryMatch(Text, Plan));
		TestEqual(FString::Printf(TEXT("plan untouched: '%s'"), Text), Plan.Steps.Num(), 0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentRulesPlanValidTest, "AgentWingman.Rules.PlanValid",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentRulesPlanValidTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::WorldContext;

	FAIAgentPlan Plan;
	if (!TestTrue(TEXT("rule matches"), AgentWingman::Rules::TryMatch(TEXT("come here"), Plan)))
	{
		return false;
	}

	FString Reason;
	TestTrue(TEXT("structure valid"), AgentWingman::PlanParser::ValidatePlan(Plan, Reason));
	TestFalse(TEXT("reply set"), Plan.Reply.IsEmpty());
	if (TestEqual(TEXT("one step"), Plan.Steps.Num(), 1))
	{
		TestEqual(TEXT("action"), Plan.Steps[0].Action, FString(MoveToTargetAction));
		TestEqual(TEXT("target"), Plan.Steps[0].TargetId, FString(TEXT("P1")));
	}

	// LLM 계획과 같은 실행 전 검증을 탄다: 플레이어가 있으면 통과, 컨텍스트에 없으면(폰 없음) 거부.
	FEntry Player;
	Player.Id = TEXT("P1");
	Player.Kind = KindPlayer;
	Player.Actor = GetMutableDefault<AActor>();
	TestTrue(TEXT("target valid"), ValidatePlanForExecution({ Player }, Plan, Reason));
	TestFalse(TEXT("no player pawn"), ValidatePlanForExecution({}, Plan, Reason));
	TestEqual(TEXT("no player reason"), Reason, FString(TEXT("UnknownTarget:P1")));
	return true;
}

// M3.5: 문장마다 어떤 계획이 되는지, 멈춤 표시, 대상이 컨텍스트에 없을 때.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentRulesPlansTest, "AgentWingman.Rules.Plans",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentRulesPlansTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::WorldContext;

	struct FCase
	{
		const TCHAR* Command;
		const TCHAR* Action;
		const TCHAR* TargetId;
		bool bStop;
	};
	const FCase Cases[] = {
		{ TEXT("따라와"), MoveToTargetAction, TEXT("P1"), false },
		{ TEXT("come here"), MoveToTargetAction, TEXT("P1"), false },
		{ TEXT("나를 따라다녀"), FollowTargetAction, TEXT("P1"), false },
		{ TEXT("계속 따라와"), FollowTargetAction, TEXT("P1"), false },
		{ TEXT("follow me"), FollowTargetAction, TEXT("P1"), false },
		{ TEXT("keep following me"), FollowTargetAction, TEXT("P1"), false },
		{ TEXT("1번 거점으로 가"), MoveToTargetAction, TEXT("CP_1"), false },
		{ TEXT("2번 거점으로 가 줘"), MoveToTargetAction, TEXT("CP_2"), false },
		{ TEXT("go to point 3"), MoveToTargetAction, TEXT("CP_3"), false },
		{ TEXT("여기 지켜"), HoldPositionAction, TEXT("P1"), false },
		{ TEXT("hold here"), HoldPositionAction, TEXT("P1"), false },
		{ TEXT("멈춰"), HoldPositionAction, TEXT(""), true },
		{ TEXT("stop!"), HoldPositionAction, TEXT(""), true },
	};

	TArray<FEntry> Entries;
	for (const TCHAR* Id : { TEXT("P1"), TEXT("CP_1"), TEXT("CP_2"), TEXT("CP_3") })
	{
		FEntry& Entry = Entries.AddDefaulted_GetRef();
		Entry.Id = Id;
		Entry.Kind = FString(Id) == TEXT("P1") ? KindPlayer : KindControlPoint;
		Entry.Actor = GetMutableDefault<AActor>();
	}

	for (const FCase& Case : Cases)
	{
		const FString Name = Case.Command;
		FAIAgentPlan Plan;
		bool bStop = !Case.bStop;
		if (!TestTrue(Name + TEXT(": matches"), AgentWingman::Rules::TryMatch(Case.Command, Plan, &bStop))
			|| !TestEqual(Name + TEXT(": one step"), Plan.Steps.Num(), 1))
		{
			continue;
		}
		TestEqual(Name + TEXT(": action"), Plan.Steps[0].Action, FString(Case.Action));
		TestEqual(Name + TEXT(": target"), Plan.Steps[0].TargetId, FString(Case.TargetId));
		TestEqual(Name + TEXT(": stop flag"), bStop, Case.bStop);
		TestFalse(Name + TEXT(": reply set, no placeholder"), Plan.Reply.IsEmpty() || Plan.Reply.Contains(TEXT("{N}")));

		FString Reason;
		TestTrue(Name + TEXT(": structure valid"), AgentWingman::PlanParser::ValidatePlan(Plan, Reason));
		TestTrue(Name + TEXT(": executable"), ValidatePlanForExecution(Entries, Plan, Reason));

		// 플레이어 폰이나 거점이 없는 컨텍스트: 대상이 필요한 명령은 거절, 멈춤은 그대로 된다.
		Reason.Reset();
		TestEqual(Name + TEXT(": empty context"), ValidatePlanForExecution({}, Plan, Reason), Case.bStop);
		TestEqual(Name + TEXT(": empty context reason"), Reason, Case.bStop ? FString() : FString(TEXT("UnknownTarget:")) + Case.TargetId);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentRulesSupersededTest, "AgentWingman.Rules.Superseded",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentRulesSupersededTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::Rules;

	TestFalse(TEXT("no move yet"), IsSuperseded(1, 0));
	TestFalse(TEXT("newer request"), IsSuperseded(3, 2));
	TestFalse(TEXT("same request"), IsSuperseded(2, 2));
	TestTrue(TEXT("older request"), IsSuperseded(1, 2));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentMetricsRequestLineTest, "AgentWingman.Metrics.RequestLine",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentMetricsRequestLineTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::Metrics;

	FAIAgentProviderResult Result;
	Result.RequestId = 7;
	Result.ParseResult.Outcome = EAIAgentParseOutcome::Plan;
	Result.ParseResult.Plan.Steps.AddDefaulted();

	// 규칙 요청: 직전 LLM 공급자의 모델 이름이 섞이면 안 된다.
	FEntry RuleEntry;
	RuleEntry.RequestId = 7;
	RuleEntry.AckMs = 1.5;
	SetProvider(RuleEntry, RuleProviderName, TEXT("test-model"), TEXT("none"));
	const FString Line = MakeLine(RuleEntry, Result);
	TestFalse(TEXT("one line"), Line.Contains(TEXT("\n")));

	const TSharedPtr<FJsonObject> Object = AgentWingman::RulesTests::ParseLine(Line);
	if (!TestTrue(TEXT("json"), Object.IsValid()))
	{
		return false;
	}

	// 기존 줄 형식(M1.3)은 그대로 있어야 한다.
	const TCHAR* const ExistingKeys[] = {
		TEXT("tsUtc"), TEXT("requestId"), TEXT("provider"), TEXT("profile"), TEXT("model"), TEXT("reasoningEffort"), TEXT("cold"),
		TEXT("elapsedSeconds"), TEXT("wallSeconds"), TEXT("result"), TEXT("detail"), TEXT("steps"), TEXT("httpStatus"), TEXT("scenarioId"),
		TEXT("schemaHash"), TEXT("promptTokens"), TEXT("completionTokens"), TEXT("cachedTokens"), TEXT("commandText"),
	};
	for (const TCHAR* Key : ExistingKeys)
	{
		TestTrue(FString::Printf(TEXT("has %s"), Key), Object->HasField(Key));
	}
	TestFalse(TEXT("request line has no event"), Object->HasField(TEXT("event")));
	TestEqual(TEXT("ackMs"), Object->GetNumberField(TEXT("ackMs")), 1.5);
	TestEqual(TEXT("rule provider"), Object->GetStringField(TEXT("provider")), FString(TEXT("Rule")));
	TestEqual(TEXT("rule profile empty"), Object->GetStringField(TEXT("profile")), FString());
	TestEqual(TEXT("rule model empty"), Object->GetStringField(TEXT("model")), FString());
	TestEqual(TEXT("rule reasoning empty"), Object->GetStringField(TEXT("reasoningEffort")), FString());
	TestEqual(TEXT("result"), Object->GetStringField(TEXT("result")), FString(TEXT("Plan")));

	// 프로필 요청은 지금처럼 프로필 이름과 모델을 남긴다.
	FEntry LocalEntry;
	SetProvider(LocalEntry, TEXT("Local"), TEXT("test-model"), TEXT("none"));
	const TSharedPtr<FJsonObject> Local = AgentWingman::RulesTests::ParseLine(MakeLine(LocalEntry, Result));
	if (TestTrue(TEXT("local json"), Local.IsValid()))
	{
		TestEqual(TEXT("local profile"), Local->GetStringField(TEXT("profile")), FString(TEXT("Local")));
		TestEqual(TEXT("local model"), Local->GetStringField(TEXT("model")), FString(TEXT("test-model")));
		TestEqual(TEXT("ackMs unknown"), Local->GetNumberField(TEXT("ackMs")), -1.0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentMetricsMoveLineTest, "AgentWingman.Metrics.MoveLine",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentMetricsMoveLineTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::Metrics;

	FMoveEntry Entry;
	Entry.RequestId = 3;
	Entry.TargetId = TEXT("CP_2");
	Entry.MoveStartMs = 12.5;
	Entry.MoveEndMs = 8000.0;
	Entry.Result = TEXT("Success");
	const FString Line = MakeMoveLine(Entry);
	TestFalse(TEXT("one line"), Line.Contains(TEXT("\n")));

	const TSharedPtr<FJsonObject> Object = AgentWingman::RulesTests::ParseLine(Line);
	if (!TestTrue(TEXT("json"), Object.IsValid()))
	{
		return false;
	}
	TestEqual(TEXT("event"), Object->GetStringField(TEXT("event")), FString(TEXT("move")));
	TestTrue(TEXT("tsUtc"), Object->HasField(TEXT("tsUtc")));
	TestEqual(TEXT("requestId"), Object->GetIntegerField(TEXT("requestId")), 3);
	TestEqual(TEXT("targetId"), Object->GetStringField(TEXT("targetId")), FString(TEXT("CP_2")));
	TestEqual(TEXT("moveStartMs"), Object->GetNumberField(TEXT("moveStartMs")), 12.5);
	TestEqual(TEXT("moveEndMs"), Object->GetNumberField(TEXT("moveEndMs")), 8000.0);
	TestEqual(TEXT("result"), Object->GetStringField(TEXT("result")), FString(TEXT("Success")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentMetricsStepLineTest, "AgentWingman.Metrics.StepLine",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentMetricsStepLineTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::Metrics;

	FStepEntry Entry;
	Entry.RequestId = 4;
	Entry.StepNumber = 2;
	Entry.Action = TEXT("MoveToTarget");
	Entry.StepStartMs = 5600.5;
	Entry.StepEndMs = 9000.0;
	Entry.Result = TEXT("Timeout");
	const FString Line = MakeStepLine(Entry);
	TestFalse(TEXT("one line"), Line.Contains(TEXT("\n")));

	const TSharedPtr<FJsonObject> Object = AgentWingman::RulesTests::ParseLine(Line);
	if (!TestTrue(TEXT("json"), Object.IsValid()))
	{
		return false;
	}
	TestEqual(TEXT("event"), Object->GetStringField(TEXT("event")), FString(TEXT("step")));
	TestTrue(TEXT("tsUtc"), Object->HasField(TEXT("tsUtc")));
	TestEqual(TEXT("requestId"), Object->GetIntegerField(TEXT("requestId")), 4);
	TestEqual(TEXT("step"), Object->GetIntegerField(TEXT("step")), 2);
	TestEqual(TEXT("action"), Object->GetStringField(TEXT("action")), FString(TEXT("MoveToTarget")));
	TestEqual(TEXT("stepStartMs"), Object->GetNumberField(TEXT("stepStartMs")), 5600.5);
	TestEqual(TEXT("stepEndMs"), Object->GetNumberField(TEXT("stepEndMs")), 9000.0);
	TestEqual(TEXT("result"), Object->GetStringField(TEXT("result")), FString(TEXT("Timeout")));

	// 콘솔로 넣은 계획: 프로필·모델이 섞이면 안 된다.
	FEntry DebugEntry;
	SetProvider(DebugEntry, DebugProviderName, TEXT("test-model"), TEXT("none"));
	TestEqual(TEXT("debug provider"), DebugEntry.Provider, FString(TEXT("Debug")));
	TestTrue(TEXT("debug profile empty"), DebugEntry.Profile.IsEmpty());
	TestTrue(TEXT("debug model empty"), DebugEntry.FallbackModel.IsEmpty());
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
