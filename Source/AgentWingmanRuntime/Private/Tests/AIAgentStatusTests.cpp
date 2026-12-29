// M3.7 자동화 테스트: AgentWingman.Status.*
// 월드 없이 상태 값 -> 머리 위 두 줄의 문구만 본다. 상태가 바뀌는 순서와 위젯은 AgentWingman.PIE.Status*.

#include "AIAgentStatusComponent.h"
#include "AIAgentProviderTypes.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentStatusDisplayTest, "AgentWingman.Status.Display",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentStatusDisplayTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::Status;

	FAIAgentWingmanStatus Status;
	TestEqual(TEXT("idle"), MakeDisplay(Status).State, FString(TEXT("대기 중")));
	TestTrue(TEXT("idle has no command"), MakeDisplay(Status).Command.IsEmpty());

	Status.CommandText = TEXT("1번 거점으로 가");
	Status.Activity = EAIAgentWingmanActivity::Moving;
	Status.TargetId = TEXT("CP_1");
	Status.StepNumber = 1;
	Status.StepCount = 1;
	TestEqual(TEXT("single step has no counter"), MakeDisplay(Status).State, FString(TEXT("이동 중: CP_1")));
	TestEqual(TEXT("command"), MakeDisplay(Status).Command, Status.CommandText);
	Status.StepCount = 2;
	TestEqual(TEXT("counter"), MakeDisplay(Status).State, FString(TEXT("이동 중: CP_1 (1/2)")));

	// 우선순위: 생각 중 > 하는 일
	Status.ThinkingCommand = TEXT("엄폐해");
	TestEqual(TEXT("thinking over work"), MakeDisplay(Status).State, FString(TEXT("생각 중... (이동 중: CP_1 (1/2))")));
	TestEqual(TEXT("thinking command"), MakeDisplay(Status).Command, Status.ThinkingCommand);

	// 실패 > 생각 중
	Status.ProblemCommand = TEXT("9번으로 가");
	Status.ProblemReason = TEXT("UnknownTarget:CP_9");
	TestEqual(TEXT("problem over thinking"), MakeDisplay(Status).State, FString(TEXT("실패: 모르는 대상")));
	TestEqual(TEXT("problem command"), MakeDisplay(Status).Command, Status.ProblemCommand);

	// 쓰러짐 > 실패
	Status.Activity = EAIAgentWingmanActivity::Dead;
	Status.StepCount = 0;
	TestEqual(TEXT("dead over all"), MakeDisplay(Status).State, FString(TEXT("쓰러짐")));
	TestTrue(TEXT("dead has no command"), MakeDisplay(Status).Command.IsEmpty());

	// 긴 명령은 한 줄로 줄인다.
	FAIAgentWingmanStatus Long;
	Long.CommandText = TEXT("0123456789\n0123456789 0123456789");
	Long.Activity = EAIAgentWingmanActivity::Holding;
	TestEqual(TEXT("shortened"), MakeDisplay(Long).Command, FString(TEXT("0123456789 0123456789 01...")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentStatusReasonsTest, "AgentWingman.Status.Reasons",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentStatusReasonsTest::RunTest(const FString& Parameters)
{
	using AgentWingman::Status::DescribeReason;

	TestEqual(TEXT("exact"), DescribeReason(TEXT("PathBlocked")), FString(TEXT("던질 길이 막힘")));
	TestEqual(TEXT("detail listed"), DescribeReason(TEXT("Failed:Unreachable")), FString(TEXT("갈 수 없는 곳")));
	TestEqual(TEXT("detail not listed"), DescribeReason(TEXT("Failed:OffPath")), FString(TEXT("길을 찾지 못함")));
	TestEqual(TEXT("value in brackets"), DescribeReason(TEXT("Cooldown(3.2s)")), FString(TEXT("수류탄 준비 중")));
	TestEqual(TEXT("tag detail"), DescribeReason(TEXT("ActivateFailed:Ability.ActivateFail.TagsBlocked")), FString(TEXT("던질 수 없는 상태")));
	TestEqual(TEXT("follow not last"), DescribeReason(TEXT("FollowNotLast:steps[0]")), FString(TEXT("따라가기는 마지막에만 됨")));
	TestEqual(TEXT("follow needs player"), DescribeReason(TEXT("FollowNeedsPlayer:CP_1")), FString(TEXT("플레이어만 따라갈 수 있음")));
	TestEqual(TEXT("cloud blocked"), DescribeReason(TEXT("CloudBlocked")), FString(TEXT("외부 전송 꺼짐")));
	TestEqual(TEXT("no recording"), DescribeReason(TEXT("NoRecording")), FString(TEXT("저장된 답 없음")));
	TestEqual(TEXT("unknown code stays"), DescribeReason(TEXT("SomethingNew:x")), FString(TEXT("SomethingNew:x")));
	return true;
}

// M3.6: 출처 글자와, 화면에 보이는 명령의 출처가 붙는지. LLM 성공 라벨은 외부 호출 없이 여기서만 본다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentStatusSourceTest, "AgentWingman.Status.Source",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentStatusSourceTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::Status;

	auto Label = [](const TCHAR* Provider, float Seconds, const TCHAR* Recorded = TEXT(""))
	{
		FAIAgentProviderResult Result;
		Result.Provider = Provider;
		Result.ElapsedSeconds = Seconds;
		Result.RecordedProfile = Recorded;
		return DescribeSource(MakeSource(Result));
	};
	TestEqual(TEXT("llm"), Label(TEXT("Gemini"), 0.7f), FString(TEXT("[LLM · Gemini 0.7초]")));
	TestEqual(TEXT("llm, request not sent"), Label(TEXT("Gemini"), 0.f), FString(TEXT("[LLM · Gemini]")));
	TestEqual(TEXT("rule"), Label(TEXT("Rule"), 0.f), FString(TEXT("[규칙]")));
	TestEqual(TEXT("recording keeps the original provider, no time"), Label(TEXT("Mock"), 7.7f, TEXT("Local")), FString(TEXT("[저장된 답 · Local]")));
	TestEqual(TEXT("recording without provider"), Label(TEXT("Mock"), 0.f), FString(TEXT("[저장된 답]")));
	TestEqual(TEXT("debug"), Label(TEXT("Debug"), 0.f), FString(TEXT("[시험]")));
	TestTrue(TEXT("no provider, no label"), Label(TEXT(""), 1.f).IsEmpty());

	FAIAgentWingmanStatus Status;
	TestTrue(TEXT("idle has no source"), MakeDisplay(Status).Source.IsEmpty());

	Status.bEngaged = true;
	TestEqual(TEXT("defending by itself"), MakeDisplay(Status).State, FString(TEXT("자동 방어: 교전 중")));
	TestEqual(TEXT("game ai"), MakeDisplay(Status).Source, FString(TEXT("[게임 AI]")));
	TestTrue(TEXT("game ai can be hidden"), MakeDisplay(Status, false).Source.IsEmpty());
	TestEqual(TEXT("engaged stays when the source is hidden"), MakeDisplay(Status, false).State, FString(TEXT("자동 방어: 교전 중")));

	Status.ThinkingCommand = TEXT("엄폐해");
	Status.ThinkingSource = MakeSource(TEXT("Gemini"));
	TestEqual(TEXT("thinking while defending"), MakeDisplay(Status).State, FString(TEXT("생각 중... (교전 중)")));
	TestEqual(TEXT("thinking source"), MakeDisplay(Status).Source, FString(TEXT("[LLM · Gemini]")));

	Status.CommandText = TEXT("여기 지켜");
	Status.CommandSource = MakeSource(TEXT("Rule"));
	Status.Activity = EAIAgentWingmanActivity::Holding;
	TestEqual(TEXT("thinking while holding and fighting"), MakeDisplay(Status).State, FString(TEXT("생각 중... (지키는 중, 교전 중)")));
	TestEqual(TEXT("still the thinking source"), MakeDisplay(Status).Source, FString(TEXT("[LLM · Gemini]")));

	Status.ProblemCommand = TEXT("9번으로 가");
	Status.ProblemReason = TEXT("UnknownTarget:CP_9");
	Status.ProblemSource = MakeSource(TEXT("Debug"));
	TestEqual(TEXT("problem source"), MakeDisplay(Status).Source, FString(TEXT("[시험]")));

	Status.ProblemReason.Reset();
	Status.ThinkingCommand.Reset();
	TestEqual(TEXT("holding and fighting"), MakeDisplay(Status).State, FString(TEXT("지키는 중, 교전 중")));
	TestEqual(TEXT("holding keeps the command source"), MakeDisplay(Status).Source, FString(TEXT("[규칙]")));

	Status.Activity = EAIAgentWingmanActivity::Done;
	TestEqual(TEXT("done does not show the fight"), MakeDisplay(Status).State, FString(TEXT("완료")));
	Status.Activity = EAIAgentWingmanActivity::Dead;
	TestTrue(TEXT("dead has no source"), MakeDisplay(Status).Source.IsEmpty());

	// M3.8 따라다니기: 이동 중과 서 있을 때의 글자가 같아 섰다 갈 때마다 바뀌지 않는다.
	FAIAgentWingmanStatus Follow;
	Follow.CommandText = TEXT("따라다녀");
	Follow.CommandSource = MakeSource(TEXT("Rule"));
	Follow.Activity = EAIAgentWingmanActivity::FollowMoving;
	Follow.TargetId = TEXT("P1");
	Follow.StepNumber = 1;
	Follow.StepCount = 1;
	TestEqual(TEXT("following, moving"), MakeDisplay(Follow).State, FString(TEXT("따라가는 중")));
	Follow.Activity = EAIAgentWingmanActivity::FollowStanding;
	TestEqual(TEXT("following, standing"), MakeDisplay(Follow).State, FString(TEXT("따라가는 중")));
	Follow.bEngaged = true;
	TestEqual(TEXT("following and fighting"), MakeDisplay(Follow).State, FString(TEXT("따라가는 중, 교전 중")));
	TestEqual(TEXT("following keeps the command source"), MakeDisplay(Follow).Source, FString(TEXT("[규칙]")));
	Follow.StepNumber = 2;
	Follow.StepCount = 2;
	Follow.ThinkingCommand = TEXT("엄폐해");
	TestEqual(TEXT("thinking while following"), MakeDisplay(Follow).State, FString(TEXT("생각 중... (따라가는 중, 교전 중 (2/2))")));

	// M3.11 이동 중 교전과 탄약 없음. 탄약이 없으면 "교전 중" 대신 보이고, 쓰러짐·실패에는 붙지 않는다.
	FAIAgentWingmanStatus Ammo;
	Ammo.CommandText = TEXT("2번 거점으로 가");
	Ammo.Activity = EAIAgentWingmanActivity::Moving;
	Ammo.TargetId = TEXT("CP_2");
	Ammo.StepNumber = 2;
	Ammo.StepCount = 3;
	Ammo.bEngaged = true;
	TestEqual(TEXT("moving and fighting"), MakeDisplay(Ammo).State, FString(TEXT("이동 중: CP_2, 교전 중 (2/3)")));
	Ammo.bOutOfAmmo = true;
	TestEqual(TEXT("no ammo replaces fighting"), MakeDisplay(Ammo).State, FString(TEXT("이동 중: CP_2, 탄약 없음 (2/3)")));
	Ammo.ThinkingCommand = TEXT("엄폐해");
	TestEqual(TEXT("thinking without ammo"), MakeDisplay(Ammo).State, FString(TEXT("생각 중... (이동 중: CP_2, 탄약 없음 (2/3))")));
	Ammo.ThinkingCommand.Reset();
	Ammo.bOutOfAmmo = false;
	Ammo.Activity = EAIAgentWingmanActivity::Approaching;
	Ammo.TargetId = TEXT("E1");
	Ammo.StepNumber = 1;
	TestEqual(TEXT("walking to a throwing spot"), MakeDisplay(Ammo).State, FString(TEXT("던질 곳으로 이동 중: E1, 교전 중 (1/3)")));
	Ammo.ThinkingCommand = TEXT("엄폐해");
	TestEqual(TEXT("thinking while walking to a throwing spot"), MakeDisplay(Ammo).State, FString(TEXT("생각 중... (던질 곳으로 이동 중: E1, 교전 중 (1/3))")));
	Ammo.ThinkingCommand.Reset();
	Ammo.bOutOfAmmo = true;
	Ammo.StepNumber = 0;
	Ammo.StepCount = 0;
	Ammo.Activity = EAIAgentWingmanActivity::Holding;
	TestEqual(TEXT("holding without ammo"), MakeDisplay(Ammo).State, FString(TEXT("지키는 중, 탄약 없음")));
	Ammo.Activity = EAIAgentWingmanActivity::Idle;
	Ammo.CommandText.Reset();
	TestEqual(TEXT("idle without ammo is not defending"), MakeDisplay(Ammo).State, FString(TEXT("대기 중, 탄약 없음")));
	Ammo.ProblemReason = TEXT("Timeout");
	TestEqual(TEXT("problem only"), MakeDisplay(Ammo).State, FString(TEXT("실패: 시간 초과")));
	Ammo.Activity = EAIAgentWingmanActivity::Dead;
	TestEqual(TEXT("dead only"), MakeDisplay(Ammo).State, FString(TEXT("쓰러짐")));

	// 출처만 달라져도 다시 그려야 한다.
	FDisplay A;
	FDisplay B;
	B.Source = TEXT("[규칙]");
	TestFalse(TEXT("source is part of equality"), A == B);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
