// M3.1 자동화 테스트: AgentWingman.Queue.* (M3.2: HoldPosition 단계 추가)
// 월드 없이 큐의 상태 전이만 본다: 순서, 실패 중단, 최대 시간, 교체, 빈 계획, 대상 소멸, 늦은 콜백, 바깥 이유의 중단.
// 실제 이동·BT·타이머는 PIE로 확인한다.

#include "AIAgentActionQueue.h"
#include "AIAgentPlanTypes.h"
#include "AIAgentWorldContext.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Controller.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace AgentWingman::QueueTests
{
	using namespace AgentWingman::Queue;

	FStep MakeQueueStep(const TCHAR* TargetId)
	{
		FStep Step;
		Step.Action = TEXT("MoveToTarget");
		Step.TargetId = TargetId;
		return Step;
	}

	const FString Success = TEXT("Success");
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentQueueOrderTest, "AgentWingman.Queue.Order",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentQueueOrderTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::QueueTests;

	FActionQueue Queue;
	TestFalse(TEXT("idle at first"), Queue.IsActive());
	TestTrue(TEXT("start"), Queue.Start(7, { MakeQueueStep(TEXT("CP_1")), MakeQueueStep(TEXT("P1")) }));
	TestTrue(TEXT("active before first step"), Queue.IsActive());
	TestFalse(TEXT("no step yet"), Queue.IsStepRunning());
	TestEqual(TEXT("step number before start"), Queue.GetStepNumber(), 0);

	const uint32 First = Queue.BeginNextStep();
	TestNotEqual(TEXT("first serial"), First, 0u);
	TestEqual(TEXT("first number"), Queue.GetStepNumber(), 1);
	TestEqual(TEXT("first target"), Queue.GetCurrentStep()->TargetId, FString(TEXT("CP_1")));
	TestEqual(TEXT("cannot begin while running"), Queue.BeginNextStep(), 0u);

	// 이미 도착해 있던 단계도 성공이다.
	TestTrue(TEXT("first done"), Queue.FinishStep(First, TEXT("AlreadyAtGoal")) == EAfterStep::HasNext);
	TestTrue(TEXT("active between steps"), Queue.IsActive());
	TestFalse(TEXT("not running between steps"), Queue.IsStepRunning());

	const uint32 Second = Queue.BeginNextStep();
	TestEqual(TEXT("second number"), Queue.GetStepNumber(), 2);
	TestEqual(TEXT("second target"), Queue.GetCurrentStep()->TargetId, FString(TEXT("P1")));
	TestTrue(TEXT("second done"), Queue.FinishStep(Second, Success) == EAfterStep::Finished);
	TestFalse(TEXT("finished"), Queue.IsActive());
	TestTrue(TEXT("result"), Queue.GetResult() == EQueueResult::Success);
	TestEqual(TEXT("request id kept"), Queue.GetRequestId(), 7);
	TestEqual(TEXT("nothing after end"), Queue.BeginNextStep(), 0u);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentQueueFailureStopsTest, "AgentWingman.Queue.FailureStops",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentQueueFailureStopsTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::QueueTests;

	const TCHAR* const FailureResults[] = { TEXT("Failed"), TEXT("Failed:Blocked"), TEXT("Failed:Aborted"), TEXT("TargetLost"), TEXT("Timeout"), TEXT("success"), TEXT("") };
	for (const TCHAR* StepResult : FailureResults)
	{
		FActionQueue Queue;
		Queue.Start(1, { MakeQueueStep(TEXT("P1")), MakeQueueStep(TEXT("CP_1")) });
		const uint32 Serial = Queue.BeginNextStep();
		TestTrue(FString::Printf(TEXT("'%s' finishes queue"), StepResult), Queue.FinishStep(Serial, StepResult) == EAfterStep::Finished);
		TestTrue(FString::Printf(TEXT("'%s' -> Failed"), StepResult), Queue.GetResult() == EQueueResult::Failed);
		TestEqual(FString::Printf(TEXT("'%s' stops at step 1"), StepResult), Queue.GetStepNumber(), 1);
		TestEqual(FString::Printf(TEXT("'%s' no next step"), StepResult), Queue.BeginNextStep(), 0u);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentQueueTimeoutTest, "AgentWingman.Queue.Timeout",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentQueueTimeoutTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::QueueTests;

	const FStep Move = MakeQueueStep(TEXT("CP_1"));
	FStep Other;
	Other.Action = TEXT("HoldPosition");
	TestEqual(TEXT("setting"), ResolveStepMaxSeconds(Move, 30.f, 0.f), 30.f);
	TestEqual(TEXT("debug override"), ResolveStepMaxSeconds(Move, 30.f, 1.f), 1.f);
	TestEqual(TEXT("negative override ignored"), ResolveStepMaxSeconds(Move, 30.f, -1.f), 30.f);
	TestEqual(TEXT("hold here has no limit"), ResolveStepMaxSeconds(Other, 30.f, 0.f), 0.f);
	TestEqual(TEXT("debug override does not shorten hold"), ResolveStepMaxSeconds(Other, 30.f, 1.f), 0.f);
	FStep HoldAt = Other;
	HoldAt.TargetId = TEXT("CP_1");
	TestEqual(TEXT("hold at target limits its move"), ResolveStepMaxSeconds(HoldAt, 30.f, 0.f), 30.f);
	TestEqual(TEXT("debug override applies to hold move"), ResolveStepMaxSeconds(HoldAt, 30.f, 1.f), 1.f);

	FStep Cast = MakeQueueStep(TEXT("E1"));
	Cast.Action = TEXT("CastAbility");
	Cast.AbilityId = TEXT("Grenade");
	TestEqual(TEXT("cast uses its own limit"), ResolveStepMaxSeconds(Cast, 30.f, 0.f), 5.f);
	TestEqual(TEXT("debug override applies to cast"), ResolveStepMaxSeconds(Cast, 30.f, 1.f), 1.f);
	TestFalse(TEXT("cast does not move"), StepNeedsMove(Cast));

	// 1단계 타이머가 2단계에서 울려도(해제 누락) 2단계는 끝나지 않는다.
	FActionQueue Queue;
	Queue.Start(1, { MakeQueueStep(TEXT("CP_1")), MakeQueueStep(TEXT("P1")) });
	const uint32 First = Queue.BeginNextStep();
	Queue.FinishStep(First, Success);
	const uint32 Second = Queue.BeginNextStep();
	TestTrue(TEXT("old timer ignored"), Queue.FinishStep(First, TEXT("Timeout")) == EAfterStep::Ignored);
	TestTrue(TEXT("second still running"), Queue.IsCurrentStep(Second));
	TestTrue(TEXT("own timer ends queue"), Queue.FinishStep(Second, TEXT("Timeout")) == EAfterStep::Finished);
	TestTrue(TEXT("timeout -> Failed"), Queue.GetResult() == EQueueResult::Failed);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentQueueReplaceTest, "AgentWingman.Queue.Replace",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentQueueReplaceTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::QueueTests;

	FActionQueue Queue;
	Queue.Start(1, { MakeQueueStep(TEXT("CP_1")), MakeQueueStep(TEXT("CP_2")) });
	const uint32 Old = Queue.BeginNextStep();

	// 끝내지 않고는 덮어쓸 수 없다.
	TestFalse(TEXT("start refused while active"), Queue.Start(2, { MakeQueueStep(TEXT("P1")) }));
	TestEqual(TEXT("old queue untouched"), Queue.GetRequestId(), 1);
	TestTrue(TEXT("old step still running"), Queue.IsCurrentStep(Old));

	TestTrue(TEXT("abort"), Queue.Abort(EQueueResult::Replaced));
	TestTrue(TEXT("replaced"), Queue.GetResult() == EQueueResult::Replaced);
	TestTrue(TEXT("new start"), Queue.Start(2, { MakeQueueStep(TEXT("P1")) }));
	TestTrue(TEXT("result reset"), Queue.GetResult() == EQueueResult::None);
	const uint32 New = Queue.BeginNextStep();
	TestNotEqual(TEXT("serial not reused"), New, Old);
	TestTrue(TEXT("old callback ignored"), Queue.FinishStep(Old, TEXT("Failed:Aborted")) == EAfterStep::Ignored);
	TestTrue(TEXT("new step finishes"), Queue.FinishStep(New, Success) == EAfterStep::Finished);
	TestTrue(TEXT("new result"), Queue.GetResult() == EQueueResult::Success);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentQueueEmptyPlanTest, "AgentWingman.Queue.EmptyPlan",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentQueueEmptyPlanTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::QueueTests;

	FActionQueue Queue;
	TestFalse(TEXT("empty not started"), Queue.Start(1, {}));
	TestFalse(TEXT("stays idle"), Queue.IsActive());
	TestFalse(TEXT("abort without queue"), Queue.Abort(EQueueResult::Cancelled));

	Queue.Start(2, { MakeQueueStep(TEXT("CP_1")) });
	const uint32 Serial = Queue.BeginNextStep();
	TestFalse(TEXT("empty refused while active"), Queue.Start(3, {}));
	TestTrue(TEXT("running step untouched"), Queue.IsCurrentStep(Serial));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentQueueTargetLostTest, "AgentWingman.Queue.TargetLost",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentQueueTargetLostTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::QueueTests;

	FStep Usable = MakeQueueStep(TEXT("CP_1"));
	Usable.Target = GetMutableDefault<AActor>();
	const FStep Lost = MakeQueueStep(TEXT("P1")); // 약참조가 비어 있다 = 사라진 대상
	FStep NoTarget;
	NoTarget.Action = TEXT("HoldPosition");
	TestTrue(TEXT("valid actor"), IsStepTargetUsable(Usable));
	TestFalse(TEXT("lost actor"), IsStepTargetUsable(Lost));
	TestTrue(TEXT("step without target"), IsStepTargetUsable(NoTarget));

	// 실행기와 같은 순서: 단계를 시작한 뒤 대상을 확인하고, 없으면 TargetLost로 끝낸다. 3단계는 시작하지 않는다.
	FActionQueue Queue;
	Queue.Start(1, { Usable, Lost, Usable });
	Queue.FinishStep(Queue.BeginNextStep(), Success);
	const uint32 Second = Queue.BeginNextStep();
	TestFalse(TEXT("second target lost"), IsStepTargetUsable(*Queue.GetCurrentStep()));
	TestTrue(TEXT("queue ends"), Queue.FinishStep(Second, TEXT("TargetLost")) == EAfterStep::Finished);
	TestTrue(TEXT("failed"), Queue.GetResult() == EQueueResult::Failed);
	TestEqual(TEXT("ended at step 2"), Queue.GetStepNumber(), 2);
	TestEqual(TEXT("third not started"), Queue.BeginNextStep(), 0u);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentQueueLateCallbackTest, "AgentWingman.Queue.LateCallback",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentQueueLateCallbackTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::QueueTests;

	FActionQueue Queue;
	TestTrue(TEXT("no queue"), Queue.FinishStep(1, Success) == EAfterStep::Ignored);

	Queue.Start(1, { MakeQueueStep(TEXT("CP_1")), MakeQueueStep(TEXT("P1")) });
	TestTrue(TEXT("serial 0"), Queue.FinishStep(0, Success) == EAfterStep::Ignored);
	const uint32 First = Queue.BeginNextStep();
	Queue.FinishStep(First, Success);
	// 단계 사이에 같은 단계의 콜백이 한 번 더 온다.
	TestTrue(TEXT("between steps"), Queue.FinishStep(First, TEXT("Failed")) == EAfterStep::Ignored);
	TestTrue(TEXT("still active"), Queue.IsActive());

	const uint32 Second = Queue.BeginNextStep();
	Queue.FinishStep(Second, Success);
	TestTrue(TEXT("after end"), Queue.FinishStep(Second, TEXT("Failed")) == EAfterStep::Ignored);
	TestTrue(TEXT("result kept"), Queue.GetResult() == EQueueResult::Success);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentQueueAbortTest, "AgentWingman.Queue.Abort",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentQueueAbortTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::QueueTests;

	for (const EQueueResult AbortResult : { EQueueResult::WingmanDied, EQueueResult::Cancelled, EQueueResult::Failed })
	{
		const TCHAR* const Name = LexToString(AbortResult);

		// 단계 진행 중.
		FActionQueue Running;
		Running.Start(1, { MakeQueueStep(TEXT("CP_1")), MakeQueueStep(TEXT("P1")) });
		const uint32 Serial = Running.BeginNextStep();
		TestTrue(FString::Printf(TEXT("%s: abort running"), Name), Running.Abort(AbortResult));
		TestTrue(FString::Printf(TEXT("%s: result"), Name), Running.GetResult() == AbortResult);
		TestTrue(FString::Printf(TEXT("%s: late callback"), Name), Running.FinishStep(Serial, Success) == EAfterStep::Ignored);
		TestEqual(FString::Printf(TEXT("%s: no next step"), Name), Running.BeginNextStep(), 0u);

		// 단계 사이(다음 틱 대기).
		FActionQueue Between;
		Between.Start(1, { MakeQueueStep(TEXT("CP_1")), MakeQueueStep(TEXT("P1")) });
		Between.FinishStep(Between.BeginNextStep(), Success);
		TestTrue(FString::Printf(TEXT("%s: abort between steps"), Name), Between.Abort(AbortResult));
		TestTrue(FString::Printf(TEXT("%s: result between steps"), Name), Between.GetResult() == AbortResult);
		TestEqual(FString::Printf(TEXT("%s: second step not started"), Name), Between.BeginNextStep(), 0u);
		TestFalse(FString::Printf(TEXT("%s: second abort"), Name), Between.Abort(EQueueResult::Replaced));
		TestTrue(FString::Printf(TEXT("%s: first reason kept"), Name), Between.GetResult() == AbortResult);
	}
	return true;
}

// M3.2: 계획 -> 큐 단계 변환과 HoldPosition의 결과 판정.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentQueueHoldTest, "AgentWingman.Queue.Hold",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentQueueHoldTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::QueueTests;
	using namespace AgentWingman::WorldContext;

	auto MakeEntry = [](const TCHAR* Id, const TCHAR* Kind)
	{
		FEntry Entry;
		Entry.Id = Id;
		Entry.Kind = Kind;
		Entry.Actor = GetMutableDefault<AActor>();
		return Entry;
	};
	const TArray<FEntry> Entries = { MakeEntry(TEXT("W1"), KindWingman), MakeEntry(TEXT("CP_1"), KindControlPoint) };

	auto MakePlanStep = [](const TCHAR* Action, const TCHAR* TargetId, float Seconds)
	{
		FAIAgentPlanStep Step;
		Step.Action = Action;
		Step.TargetId = TargetId;
		Step.DurationSeconds = Seconds;
		return Step;
	};
	FAIAgentPlan Plan;
	Plan.Steps = { MakePlanStep(MoveToTargetAction, TEXT("CP_1"), 0.f), MakePlanStep(HoldPositionAction, TEXT("CP_1"), 5.f),
		MakePlanStep(HoldPositionAction, TEXT("W1"), 3.f), MakePlanStep(HoldPositionAction, TEXT(""), 0.f) };

	const TArray<FStep> Steps = BuildSteps(Entries, Plan);
	if (!TestEqual(TEXT("step count"), Steps.Num(), 4))
	{
		return false;
	}
	TestTrue(TEXT("move needs move"), StepNeedsMove(Steps[0]));
	TestTrue(TEXT("move target resolved"), Steps[0].Target.IsValid());
	TestTrue(TEXT("hold at CP_1 moves first"), StepNeedsMove(Steps[1]));
	TestTrue(TEXT("hold target resolved"), Steps[1].Target.IsValid());
	TestEqual(TEXT("duration kept"), Steps[1].DurationSeconds, 5.f);
	// 동료 자신을 지키라는 것은 지금 자리를 지키라는 뜻이다.
	TestFalse(TEXT("hold W1 stays here"), StepNeedsMove(Steps[2]));
	TestTrue(TEXT("hold W1 target cleared"), Steps[2].TargetId.IsEmpty());
	TestEqual(TEXT("hold W1 duration kept"), Steps[2].DurationSeconds, 3.f);
	TestFalse(TEXT("hold without target stays here"), StepNeedsMove(Steps[3]));

	TestTrue(TEXT("Holding is success"), IsStepSuccess(HoldingResult));
	FActionQueue Queue;
	Queue.Start(1, { Steps[0], Steps[3] });
	const uint32 First = Queue.BeginNextStep();
	TestTrue(TEXT("step remains after first"), Queue.HasStepAfterCurrent());
	Queue.FinishStep(First, Success);
	const uint32 Second = Queue.BeginNextStep();
	TestFalse(TEXT("no step after last"), Queue.HasStepAfterCurrent());
	TestTrue(TEXT("holding ends queue"), Queue.FinishStep(Second, HoldingResult) == EAfterStep::Finished);
	TestTrue(TEXT("queue success"), Queue.GetResult() == EQueueResult::Success);
	return true;
}

// M3.8: FollowTarget은 최대 시간이 없고, 대상은 폰이 아니라 컨트롤러로 본다. 스스로 끝나지 않으므로 결과는 바깥 이유뿐이다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentQueueFollowTest, "AgentWingman.Queue.Follow",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentQueueFollowTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::QueueTests;

	FStep Follow;
	Follow.Action = AgentWingman::WorldContext::FollowTargetAction;
	Follow.TargetId = TEXT("P1");
	TestTrue(TEXT("follow step"), IsFollowStep(Follow));
	TestFalse(TEXT("move is not follow"), IsFollowStep(MakeQueueStep(TEXT("P1"))));
	TestFalse(TEXT("not a one-time move"), StepNeedsMove(Follow));
	TestEqual(TEXT("no limit"), ResolveStepMaxSeconds(Follow, 30.f, 0.f), 0.f);
	TestEqual(TEXT("debug limit does not apply"), ResolveStepMaxSeconds(Follow, 30.f, 1.f), 0.f);

	TestFalse(TEXT("no controller"), IsStepTargetUsable(Follow));
	Follow.FollowController = GetMutableDefault<AController>();
	TestTrue(TEXT("controller without a pawn is enough"), IsStepTargetUsable(Follow));

	FActionQueue Queue;
	Queue.Start(1, { Follow });
	Queue.BeginNextStep();
	TestTrue(TEXT("replaced while following"), Queue.Abort(EQueueResult::Replaced));
	TestTrue(TEXT("result"), Queue.GetResult() == EQueueResult::Replaced);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
