// M2.2 자동화 테스트: AgentWingman.Context.*
// 월드 없이 보는 부분만: 컨텍스트 JSON 형식, 대상 ID 검증(없는 ID·무효 포인터), 해시 결정성, 거점 정렬, 단계 처리, 녹화의 컨텍스트 해시.
// 실제 액터·이동은 PIE로 확인한다.

#include "AIAgentPlanTypes.h"
#include "AIAgentRecording.h"
#include "AIAgentWorldContext.h"
#include "GameFramework/Actor.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace AgentWingman::ContextTests
{
	using namespace AgentWingman::WorldContext;

	FEntry MakeEntry(const TCHAR* Id, const TCHAR* Kind, float DistanceMeters)
	{
		FEntry Entry;
		Entry.Id = Id;
		Entry.Kind = Kind;
		Entry.DistanceMeters = DistanceMeters;
		return Entry;
	}

	FAIAgentPlanStep MakeStep(const TCHAR* Action, const TCHAR* TargetId = TEXT(""))
	{
		FAIAgentPlanStep Step;
		Step.Action = Action;
		Step.TargetId = TargetId;
		return Step;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentContextJsonTest, "AgentWingman.Context.Json",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentContextJsonTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::ContextTests;

	const TArray<FEntry> Entries = {
		MakeEntry(TEXT("P1"), KindPlayer, 12.34f),
		MakeEntry(TEXT("W1"), KindWingman, 0.f),
		MakeEntry(TEXT("CP_1"), KindControlPoint, -1.f), // 거리 모름 -> 필드 없음
	};
	TestEqual(TEXT("json"), BuildContextJson(Entries),
		FString(TEXT(R"({"entities":[{"id":"P1","kind":"Player","distanceM":12.3},{"id":"W1","kind":"Wingman","distanceM":0.0},{"id":"CP_1","kind":"ControlPoint"}]})")));
	TestEqual(TEXT("empty json"), BuildContextJson({}), FString(TEXT(R"({"entities":[]})")));
	TestEqual(TEXT("ids"), DescribeIds(Entries), FString(TEXT("P1 W1 CP_1")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentContextValidateTest, "AgentWingman.Context.Validate",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentContextValidateTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::ContextTests;

	// 액터 약참조가 비어 있다 = 무효 포인터(사라진 대상).
	const TArray<FEntry> Entries = { MakeEntry(TEXT("P1"), KindPlayer, 3.f), MakeEntry(TEXT("W1"), KindWingman, 0.f), MakeEntry(TEXT("CP_1"), KindControlPoint, 40.f) };

	struct FCase
	{
		const TCHAR* Name;
		TArray<FAIAgentPlanStep> Steps;
		bool bExpectValid;
		const TCHAR* ExpectReason;
	};
	const FCase Cases[] = {
		{ TEXT("unknown id"), { MakeStep(TEXT("MoveToTarget"), TEXT("player")) }, false, TEXT("UnknownTarget:player") },
		{ TEXT("case sensitive"), { MakeStep(TEXT("MoveToTarget"), TEXT("p1")) }, false, TEXT("UnknownTarget:p1") },
		{ TEXT("invalid pointer"), { MakeStep(TEXT("MoveToTarget"), TEXT("P1")) }, false, TEXT("TargetInvalid:P1") },
		// 동료 자신은 이동·어빌리티의 대상이 될 수 없다. HoldPosition은 자신이라는 이유로 막지 않는다(여기서는 빈 포인터라 TargetInvalid).
		{ TEXT("move to self"), { MakeStep(TEXT("MoveToTarget"), TEXT("W1")) }, false, TEXT("TargetIsSelf:W1") },
		{ TEXT("cast on self"), { MakeStep(TEXT("CastAbility"), TEXT("W1")) }, false, TEXT("TargetIsSelf:W1") },
		{ TEXT("hold self"), { MakeStep(TEXT("HoldPosition"), TEXT("W1")) }, false, TEXT("TargetInvalid:W1") },
		// 모든 단계를 본다: 두 번째 단계의 없는 ID도 막는다.
		{ TEXT("later step checked"), { MakeStep(TEXT("HoldPosition")), MakeStep(TEXT("MoveToTarget"), TEXT("CP_9")) }, false, TEXT("UnknownTarget:CP_9") },
		{ TEXT("no target ids"), { MakeStep(TEXT("HoldPosition")) }, true, TEXT("") },
	};

	for (const FCase& Case : Cases)
	{
		FAIAgentPlan Plan;
		Plan.Steps = Case.Steps;
		FString Reason;
		const bool bValid = ValidatePlanTargets(Entries, Plan, Reason);
		TestEqual(FString::Printf(TEXT("%s: valid"), Case.Name), bValid, Case.bExpectValid);
		if (!Case.bExpectValid)
		{
			TestEqual(FString::Printf(TEXT("%s: reason"), Case.Name), Reason, FString(Case.ExpectReason));
		}
	}

	TestNotNull(TEXT("find exact"), FindEntry(Entries, TEXT("CP_1")));
	TestNull(TEXT("find other case"), FindEntry(Entries, TEXT("cp_1")));
	TestFalse(TEXT("null actor is not usable"), IsActorUsableTarget(nullptr));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentContextHashTest, "AgentWingman.Context.Hash",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentContextHashTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::ContextTests;

	const TArray<FEntry> A = { MakeEntry(TEXT("P1"), KindPlayer, 3.f), MakeEntry(TEXT("W1"), KindWingman, 0.f), MakeEntry(TEXT("CP_1"), KindControlPoint, 40.f) };
	// 거리와 순서만 다르다 -> 같은 해시(M2 결정: ID·종류 집합만).
	const TArray<FEntry> B = { MakeEntry(TEXT("CP_1"), KindControlPoint, 12.f), MakeEntry(TEXT("P1"), KindPlayer, 99.f), MakeEntry(TEXT("W1"), KindWingman, -1.f) };
	// 항목이 하나 빠졌다 -> 다른 해시.
	const TArray<FEntry> C = { MakeEntry(TEXT("W1"), KindWingman, 0.f), MakeEntry(TEXT("CP_1"), KindControlPoint, 40.f) };
	// 종류가 다르다 -> 다른 해시.
	const TArray<FEntry> D = { MakeEntry(TEXT("P1"), KindWingman, 3.f), MakeEntry(TEXT("W1"), KindWingman, 0.f), MakeEntry(TEXT("CP_1"), KindControlPoint, 40.f) };

	const FString HashA = ComputeContextHash(A);
	TestEqual(TEXT("hash length"), HashA.Len(), 12);
	TestEqual(TEXT("same hash on repeat"), ComputeContextHash(A), HashA);
	TestEqual(TEXT("distance and order ignored"), ComputeContextHash(B), HashA);
	TestNotEqual(TEXT("missing entry changes hash"), ComputeContextHash(C), HashA);
	TestNotEqual(TEXT("kind changes hash"), ComputeContextHash(D), HashA);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentContextControlPointOrderTest, "AgentWingman.Context.ControlPointOrder",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentContextControlPointOrderTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::WorldContext;

	// 순회 순서가 달라도 이름순 번호는 같다(CP 번호 고정).
	const TArray<FString> NamesA = { TEXT("B_ControlPointVolume_C_UAID_3"), TEXT("B_ControlPointVolume_C_UAID_1"), TEXT("B_ControlPointVolume_C_UAID_2") };
	const TArray<FString> NamesB = { TEXT("B_ControlPointVolume_C_UAID_2"), TEXT("B_ControlPointVolume_C_UAID_3"), TEXT("B_ControlPointVolume_C_UAID_1") };

	auto Sorted = [](const TArray<FString>& Names)
	{
		TArray<FString> Out;
		for (const int32 Index : MakeNameOrder(Names))
		{
			Out.Add(Names[Index]);
		}
		return Out;
	};

	const TArray<FString> Expected = { TEXT("B_ControlPointVolume_C_UAID_1"), TEXT("B_ControlPointVolume_C_UAID_2"), TEXT("B_ControlPointVolume_C_UAID_3") };
	TestEqual(TEXT("order A"), Sorted(NamesA), Expected);
	TestEqual(TEXT("order B"), Sorted(NamesB), Expected);
	TestEqual(TEXT("indices A"), MakeNameOrder(NamesA), TArray<int32>{ 1, 2, 0 });
	TestEqual(TEXT("empty"), MakeNameOrder({}).Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentContextStepsTest, "AgentWingman.Context.Steps",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentContextStepsTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::ContextTests;

	// 쓸 수 있는 대상(체력 컴포넌트 없는 유효한 액터).
	TArray<FEntry> Entries = { MakeEntry(TEXT("P1"), KindPlayer, 3.f), MakeEntry(TEXT("CP_1"), KindControlPoint, 40.f) };
	for (FEntry& Entry : Entries)
	{
		Entry.Actor = GetMutableDefault<AActor>();
	}

	FString Reason;
	FAIAgentPlan Moves;
	Moves.Steps = { MakeStep(TEXT("MoveToTarget"), TEXT("CP_1")), MakeStep(TEXT("MoveToTarget"), TEXT("P1")) };
	TestTrue(TEXT("all moves accepted"), ValidatePlanForExecution(Entries, Moves, Reason));

	// 지원하지 않는 단계가 뒤에 하나만 있어도 전체를 거절한다.
	FAIAgentPlan Mixed;
	Mixed.Steps = { MakeStep(TEXT("MoveToTarget"), TEXT("P1")), MakeStep(TEXT("Dance"), TEXT("P1")) };
	TestFalse(TEXT("unsupported step rejects plan"), ValidatePlanForExecution(Entries, Mixed, Reason));
	TestEqual(TEXT("unsupported reason"), Reason, FString(TEXT("UnsupportedStep:Dance")));

	// 뒤 단계의 없는 대상도 전체를 거절한다.
	FAIAgentPlan BadTarget;
	BadTarget.Steps = { MakeStep(TEXT("MoveToTarget"), TEXT("P1")), MakeStep(TEXT("MoveToTarget"), TEXT("CP_9")) };
	TestFalse(TEXT("bad target rejects plan"), ValidatePlanForExecution(Entries, BadTarget, Reason));
	TestEqual(TEXT("bad target reason"), Reason, FString(TEXT("UnknownTarget:CP_9")));

	TestTrue(TEXT("empty plan passes"), ValidatePlanForExecution(Entries, FAIAgentPlan(), Reason));
	TestFalse(TEXT("action name is case sensitive"), IsActionSupported(TEXT("movetotarget")));
	return true;
}

// M3.2: HoldPosition의 실행 전 규칙.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentContextHoldRulesTest, "AgentWingman.Context.HoldRules",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentContextHoldRulesTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::ContextTests;

	TArray<FEntry> Entries = { MakeEntry(TEXT("W1"), KindWingman, 0.f), MakeEntry(TEXT("CP_1"), KindControlPoint, 40.f) };
	for (FEntry& Entry : Entries)
	{
		Entry.Actor = GetMutableDefault<AActor>();
	}
	const FAIAgentPlanStep Move = MakeStep(TEXT("MoveToTarget"), TEXT("CP_1"));
	const FAIAgentPlanStep Hold = MakeStep(TEXT("HoldPosition"));
	FAIAgentPlanStep TimedHold = Hold;
	TimedHold.DurationSeconds = 5.f;

	struct FCase
	{
		const TCHAR* Name;
		TArray<FAIAgentPlanStep> Steps;
		const TCHAR* ExpectReason; // 비어 있으면 통과해야 한다
	};
	const FCase Cases[] = {
		{ TEXT("hold only"), { Hold }, TEXT("") },
		{ TEXT("hold last"), { Move, Hold }, TEXT("") },
		{ TEXT("timed hold in the middle"), { TimedHold, Move }, TEXT("") },
		{ TEXT("timed hold last"), { Move, TimedHold }, TEXT("") },
		{ TEXT("untimed hold first"), { Hold, Move }, TEXT("HoldNeedsDuration:steps[0]") },
		{ TEXT("untimed hold in the middle"), { Move, Hold, Hold }, TEXT("HoldNeedsDuration:steps[1]") },
		{ TEXT("hold self"), { MakeStep(TEXT("HoldPosition"), TEXT("W1")) }, TEXT("") },
		{ TEXT("move self still rejected"), { MakeStep(TEXT("MoveToTarget"), TEXT("W1")) }, TEXT("TargetIsSelf:W1") },
		{ TEXT("hold unknown target"), { MakeStep(TEXT("HoldPosition"), TEXT("CP_9")) }, TEXT("UnknownTarget:CP_9") },
	};
	for (const FCase& Case : Cases)
	{
		FAIAgentPlan Plan;
		Plan.Steps = Case.Steps;
		FString Reason;
		const bool bValid = ValidatePlanForExecution(Entries, Plan, Reason);
		TestEqual(FString::Printf(TEXT("%s: valid"), Case.Name), bValid, FCString::Strlen(Case.ExpectReason) == 0);
		TestEqual(FString::Printf(TEXT("%s: reason"), Case.Name), Reason, FString(Case.ExpectReason));
	}
	return true;
}

// M3.4: CastAbility의 실행 전 규칙(허용 목록, 대상 필수, 자기 자신 금지).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentContextCastRulesTest, "AgentWingman.Context.CastRules",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentContextCastRulesTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::ContextTests;

	TArray<FEntry> Entries = { MakeEntry(TEXT("P1"), KindPlayer, 3.f), MakeEntry(TEXT("W1"), KindWingman, 0.f),
		MakeEntry(TEXT("CP_1"), KindControlPoint, 40.f), MakeEntry(TEXT("E1"), KindEnemy, 12.f) };
	for (FEntry& Entry : Entries)
	{
		Entry.Actor = GetMutableDefault<AActor>();
	}
	auto MakeCast = [](const TCHAR* AbilityId, const TCHAR* TargetId)
	{
		FAIAgentPlanStep Step = MakeStep(TEXT("CastAbility"), TargetId);
		Step.AbilityId = AbilityId;
		return Step;
	};
	const FAIAgentPlanStep Move = MakeStep(TEXT("MoveToTarget"), TEXT("CP_1"));

	struct FCase
	{
		const TCHAR* Name;
		TArray<FAIAgentPlanStep> Steps;
		const TCHAR* ExpectReason; // 비어 있으면 통과해야 한다
	};
	const FCase Cases[] = {
		{ TEXT("grenade at enemy"), { MakeCast(TEXT("Grenade"), TEXT("E1")) }, TEXT("") },
		{ TEXT("grenade at control point"), { MakeCast(TEXT("Grenade"), TEXT("CP_1")) }, TEXT("") },
		{ TEXT("grenade at player"), { MakeCast(TEXT("Grenade"), TEXT("P1")) }, TEXT("") },
		{ TEXT("grenade, move, hold"), { MakeCast(TEXT("Grenade"), TEXT("E1")), Move, MakeStep(TEXT("HoldPosition")) }, TEXT("") },
		{ TEXT("not in the list"), { MakeCast(TEXT("Dash"), TEXT("E1")) }, TEXT("AbilityNotAllowed:Dash") },
		{ TEXT("case sensitive"), { MakeCast(TEXT("grenade"), TEXT("E1")) }, TEXT("AbilityNotAllowed:grenade") },
		{ TEXT("no target"), { MakeCast(TEXT("Grenade"), TEXT("")) }, TEXT("AbilityNeedsTarget:Grenade") },
		{ TEXT("self"), { MakeCast(TEXT("Grenade"), TEXT("W1")) }, TEXT("TargetIsSelf:W1") },
		{ TEXT("unknown target"), { MakeCast(TEXT("Grenade"), TEXT("E9")) }, TEXT("UnknownTarget:E9") },
		{ TEXT("bad cast after a good step"), { Move, MakeCast(TEXT("Dash"), TEXT("")) }, TEXT("AbilityNotAllowed:Dash") },
	};
	for (const FCase& Case : Cases)
	{
		FAIAgentPlan Plan;
		Plan.Steps = Case.Steps;
		FString Reason;
		const bool bValid = ValidatePlanForExecution(Entries, Plan, Reason);
		TestEqual(FString::Printf(TEXT("%s: valid"), Case.Name), bValid, FCString::Strlen(Case.ExpectReason) == 0);
		TestEqual(FString::Printf(TEXT("%s: reason"), Case.Name), Reason, FString(Case.ExpectReason));
	}
	return true;
}

// M3.8: FollowTarget은 마지막 단계만, 대상은 플레이어만.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentContextFollowRulesTest, "AgentWingman.Context.FollowRules",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentContextFollowRulesTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::ContextTests;

	TArray<FEntry> Entries = { MakeEntry(TEXT("P1"), KindPlayer, 3.f), MakeEntry(TEXT("W1"), KindWingman, 0.f),
		MakeEntry(TEXT("CP_1"), KindControlPoint, 40.f), MakeEntry(TEXT("E1"), KindEnemy, 12.f) };
	for (FEntry& Entry : Entries)
	{
		Entry.Actor = GetMutableDefault<AActor>();
	}
	const FAIAgentPlanStep Follow = MakeStep(TEXT("FollowTarget"), TEXT("P1"));
	const FAIAgentPlanStep Move = MakeStep(TEXT("MoveToTarget"), TEXT("CP_1"));

	struct FCase
	{
		const TCHAR* Name;
		TArray<FAIAgentPlanStep> Steps;
		const TCHAR* ExpectReason; // 비어 있으면 통과해야 한다
	};
	const FCase Cases[] = {
		{ TEXT("follow only"), { Follow }, TEXT("") },
		{ TEXT("follow last"), { Move, Follow }, TEXT("") },
		{ TEXT("follow first"), { Follow, Move }, TEXT("FollowNotLast:steps[0]") },
		{ TEXT("follow in the middle"), { Move, Follow, Move }, TEXT("FollowNotLast:steps[1]") },
		{ TEXT("follow twice"), { Follow, Follow }, TEXT("FollowNotLast:steps[0]") },
		{ TEXT("follow enemy"), { MakeStep(TEXT("FollowTarget"), TEXT("E1")) }, TEXT("FollowNeedsPlayer:E1") },
		{ TEXT("follow control point"), { MakeStep(TEXT("FollowTarget"), TEXT("CP_1")) }, TEXT("FollowNeedsPlayer:CP_1") },
		{ TEXT("follow self"), { MakeStep(TEXT("FollowTarget"), TEXT("W1")) }, TEXT("FollowNeedsPlayer:W1") },
		{ TEXT("follow nobody"), { MakeStep(TEXT("FollowTarget")) }, TEXT("FollowNeedsPlayer:") },
		{ TEXT("follow unknown"), { MakeStep(TEXT("FollowTarget"), TEXT("P9")) }, TEXT("UnknownTarget:P9") },
	};
	for (const FCase& Case : Cases)
	{
		FAIAgentPlan Plan;
		Plan.Steps = Case.Steps;
		FString Reason;
		const bool bValid = ValidatePlanForExecution(Entries, Plan, Reason);
		TestEqual(FString::Printf(TEXT("%s: valid"), Case.Name), bValid, FCString::Strlen(Case.ExpectReason) == 0);
		TestEqual(FString::Printf(TEXT("%s: reason"), Case.Name), Reason, FString(Case.ExpectReason));
	}
	return true;
}

// M3.8: 말하지 않은 지키기 시간만 뺀다. 말한 시간과 중간 단계의 시간은 그대로다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentContextUnspokenHoldTest, "AgentWingman.Context.UnspokenHold",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentContextUnspokenHoldTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::ContextTests;

	for (const TCHAR* Text : { TEXT("1번 거점으로 가서 20초 동안 지켜"), TEXT("1분만 지켜"), TEXT("잠깐 지켜"), TEXT("거기서 잠시 기다려"), TEXT("한 시간 지켜"),
		TEXT("hold it for 10 seconds"), TEXT("hold for 10"), TEXT("hold 10s"), TEXT("hold 5 sec"), TEXT("Wait a moment."), TEXT("hold for a while"), TEXT("Hold a MINUTE"), TEXT("守住10秒") })
	{
		TestTrue(FString::Printf(TEXT("time: '%s'"), Text), MentionsTime(Text));
	}
	for (const TCHAR* Text : { TEXT(""), TEXT("적한테 수류탄 던지고 1번 거점으로 가서 지켜"), TEXT("throw a grenade at the enemy, then go to point 2 and hold it"),
		TEXT("hold point 1"), TEXT("wingman, hold here"), TEXT("CP_2로 가서 지켜") })
	{
		TestFalse(FString::Printf(TEXT("no time: '%s'"), Text), MentionsTime(Text));
	}

	FAIAgentPlanStep TimedHold = MakeStep(TEXT("HoldPosition"));
	TimedHold.DurationSeconds = 15.f;
	const FAIAgentPlanStep Move = MakeStep(TEXT("MoveToTarget"), TEXT("CP_1"));
	auto MakePlan = [](TArray<FAIAgentPlanStep> Steps, const TCHAR* Reply)
	{
		FAIAgentPlan Plan;
		Plan.Steps = MoveTemp(Steps);
		Plan.Reply = Reply;
		return Plan;
	};

	FAIAgentPlan Plan = MakePlan({ Move, TimedHold }, TEXT("1번 거점을 지킬게."));
	TestEqual(TEXT("dropped"), DropUnspokenHoldDuration(TEXT("1번 거점으로 가서 지켜"), Plan), 15.f);
	TestEqual(TEXT("last hold has no time"), Plan.Steps[1].DurationSeconds, 0.f);
	TestEqual(TEXT("reply without time is kept"), Plan.Reply, FString(TEXT("1번 거점을 지킬게.")));

	Plan = MakePlan({ TimedHold }, TEXT("15초 동안 지킬게."));
	DropUnspokenHoldDuration(TEXT("거기를 지켜"), Plan);
	TestFalse(TEXT("korean reply no longer names a time"), Plan.Reply.IsEmpty() || MentionsTime(Plan.Reply));
	TestTrue(TEXT("korean reply stays korean"), Plan.Reply.Contains(TEXT("지킬게")));
	Plan = MakePlan({ TimedHold }, TEXT("Holding for 15 seconds."));
	DropUnspokenHoldDuration(TEXT("hold that point"), Plan);
	TestTrue(TEXT("english reply"), Plan.Reply.Contains(TEXT("hold until")) && !MentionsTime(Plan.Reply));

	Plan = MakePlan({ Move, TimedHold }, TEXT("15초 지킬게."));
	TestEqual(TEXT("spoken time kept"), DropUnspokenHoldDuration(TEXT("1번 거점으로 가서 15초 지켜"), Plan), 0.f);
	TestEqual(TEXT("spoken duration"), Plan.Steps[1].DurationSeconds, 15.f);
	TestEqual(TEXT("spoken reply"), Plan.Reply, FString(TEXT("15초 지킬게.")));

	Plan = MakePlan({ TimedHold, Move }, TEXT("ok"));
	TestEqual(TEXT("middle hold kept"), DropUnspokenHoldDuration(TEXT("여기 지키다가 1번 거점으로 가"), Plan), 0.f);
	TestEqual(TEXT("middle duration"), Plan.Steps[0].DurationSeconds, 15.f);

	Plan = MakePlan({ TimedHold, Move, TimedHold }, TEXT("ok"));
	DropUnspokenHoldDuration(TEXT("여기 지키다가 1번 거점으로 가서 지켜"), Plan);
	TestTrue(TEXT("only the last hold changes"), Plan.Steps[0].DurationSeconds == 15.f && Plan.Steps[2].DurationSeconds == 0.f);

	Plan = MakePlan({}, TEXT("ok"));
	TestEqual(TEXT("empty plan"), DropUnspokenHoldDuration(TEXT("지켜"), Plan), 0.f);
	return true;
}

// M3.2: 적은 가까운 순으로 최대 3명.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentContextNearestOrderTest, "AgentWingman.Context.NearestOrder",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentContextNearestOrderTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::WorldContext;

	TestEqual(TEXT("nearest three of five"), MakeNearestOrder({ 50.0, 10.0, 40.0, 20.0, 30.0 }, MaxEnemyEntries), TArray<int32>{ 1, 3, 4 });
	TestEqual(TEXT("fewer than max"), MakeNearestOrder({ 5.0, 1.0 }, MaxEnemyEntries), TArray<int32>{ 1, 0 });
	TestEqual(TEXT("same distance keeps order"), MakeNearestOrder({ 7.0, 7.0, 1.0 }, MaxEnemyEntries), TArray<int32>{ 2, 0, 1 });
	TestEqual(TEXT("no enemies"), MakeNearestOrder({}, MaxEnemyEntries).Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentContextRecordingHashTest, "AgentWingman.Context.RecordingHash",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentContextRecordingHashTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::Recording;

	FAIAgentProviderResult Result;
	Result.HttpStatus = 200;
	Result.ResponseBody = TEXT("{}");

	// 녹화 파일에 contextHash가 저장되고 다시 읽힌다.
	const FRecording Recorded = MakeRecording(TEXT("come here"), TEXT("Local"), TEXT("ChatCompletions"), Result, TEXT("abcdef012345"));
	FRecording Loaded;
	FString Error;
	TestTrue(TEXT("round trip"), FromJsonString(ToJsonString(Recorded), Loaded, Error));
	TestEqual(TEXT("context hash kept"), Loaded.ContextHash, FString(TEXT("abcdef012345")));

	// M1 고정 자료처럼 해시가 없으면 키도 쓰지 않는다.
	const FRecording NoHash = MakeRecording(TEXT("come here"), TEXT("Local"), TEXT("ChatCompletions"), Result);
	TestFalse(TEXT("no key without hash"), ToJsonString(NoHash).Contains(TEXT("contextHash")));

	// 재생 경고 조건: 둘 다 있고 다를 때만.
	TestTrue(TEXT("mismatch"), IsContextHashMismatch(Loaded, TEXT("000000000000")));
	TestFalse(TEXT("same"), IsContextHashMismatch(Loaded, TEXT("abcdef012345")));
	TestFalse(TEXT("recording without hash"), IsContextHashMismatch(NoHash, TEXT("000000000000")));
	TestFalse(TEXT("request without hash"), IsContextHashMismatch(Loaded, FString()));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
