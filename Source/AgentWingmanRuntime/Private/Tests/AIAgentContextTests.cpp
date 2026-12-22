// M2.2 자동화 테스트: AgentWingman.Context.*
// 월드 없이 보는 부분만: 컨텍스트 JSON 형식, 대상 ID 검증(없는 ID·무효 포인터), 해시 결정성, 거점 정렬, 단계 처리, 녹화의 컨텍스트 해시.
// 실제 액터·이동은 PIE로 확인한다.

#include "AIAgentPlanTypes.h"
#include "AIAgentRecording.h"
#include "AIAgentWorldContext.h"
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
		// 동료 자신은 이동 대상이 될 수 없다. 다른 행동이면 자신이라는 이유로 막지 않는다(여기서는 빈 포인터라 TargetInvalid).
		{ TEXT("move to self"), { MakeStep(TEXT("MoveToTarget"), TEXT("W1")) }, false, TEXT("TargetIsSelf:W1") },
		{ TEXT("other action on self"), { MakeStep(TEXT("CastAbility"), TEXT("W1")) }, false, TEXT("TargetInvalid:W1") },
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

	FAIAgentPlan Mixed;
	Mixed.Steps = { MakeStep(TEXT("HoldPosition")), MakeStep(TEXT("MoveToTarget"), TEXT("P1")), MakeStep(TEXT("CastAbility")), MakeStep(TEXT("MoveToTarget"), TEXT("CP_1")) };
	const FStepSelection MixedSelection = SelectSteps(Mixed);
	TestEqual(TEXT("first MoveToTarget"), MixedSelection.ExecuteIndex, 1);
	TestEqual(TEXT("skipped others in order"), MixedSelection.SkippedActions,
		TArray<FString>{ TEXT("HoldPosition"), TEXT("CastAbility"), TEXT("MoveToTarget") });

	FAIAgentPlan NoMove;
	NoMove.Steps = { MakeStep(TEXT("HoldPosition")), MakeStep(TEXT("CastAbility")) };
	const FStepSelection NoMoveSelection = SelectSteps(NoMove);
	TestEqual(TEXT("no supported step"), NoMoveSelection.ExecuteIndex, static_cast<int32>(INDEX_NONE));
	TestEqual(TEXT("all skipped"), NoMoveSelection.SkippedActions.Num(), 2);

	const FStepSelection EmptySelection = SelectSteps(FAIAgentPlan());
	TestEqual(TEXT("empty plan"), EmptySelection.ExecuteIndex, static_cast<int32>(INDEX_NONE));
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
