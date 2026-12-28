// M1.2 자동화 테스트: AgentWingman.Provider.*
// 네트워크를 쓰지 않는다. Chat Completions 요청 본문 모양과 로컬 호스트 판정만 본다.

#include "AIAgentAbilities.h"
#include "AIAgentWorldContext.h"
#include "AIAgentHttpProvider.h"
#include "AIAgentPlanSchema.h"
#include "AIAgentSettings.h"
#include "AIAgentWireFormat.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/IConsoleManager.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentProviderChatCompletionsBodyTest, "AgentWingman.Provider.ChatCompletionsBody",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentProviderChatCompletionsBodyTest::RunTest(const FString& Parameters)
{
	FAIAgentProviderProfile Profile;
	Profile.Name = TEXT("Test");
	Profile.BaseUrl = TEXT("http://localhost:11434/v1");
	Profile.Model = TEXT("test-model");

	FAIAgentProviderRequest Request;
	Request.CommandText = TEXT("follow me");

	const FAIAgentChatCompletionsFormat Format{};
	FString Error;

	// 능력 플래그 끔: tool_choice·parallel_tool_calls·reasoning_effort 없음
	{
		const TSharedPtr<FJsonObject> Body = Format.BuildRequestObject(Profile, Request, Error);
		if (!TestTrue(TEXT("Body built"), Body.IsValid()))
		{
			return false;
		}

		TestEqual(TEXT("model"), Body->GetStringField(TEXT("model")), FString(TEXT("test-model")));
		TestFalse(TEXT("stream is false"), Body->GetBoolField(TEXT("stream")));
		TestFalse(TEXT("no tool_choice"), Body->HasField(TEXT("tool_choice")));
		TestFalse(TEXT("no parallel_tool_calls"), Body->HasField(TEXT("parallel_tool_calls")));
		TestFalse(TEXT("no reasoning_effort"), Body->HasField(TEXT("reasoning_effort")));

		const TArray<TSharedPtr<FJsonValue>>& Messages = Body->GetArrayField(TEXT("messages"));
		if (TestEqual(TEXT("messages count"), Messages.Num(), 2))
		{
			TestEqual(TEXT("messages[0].role"), Messages[0]->AsObject()->GetStringField(TEXT("role")), FString(TEXT("system")));
			TestEqual(TEXT("messages[1].role"), Messages[1]->AsObject()->GetStringField(TEXT("role")), FString(TEXT("user")));
			const FString UserContent = Messages[1]->AsObject()->GetStringField(TEXT("content"));
			TestTrue(TEXT("user content ends with command"), UserContent.EndsWith(TEXT("Command: follow me")));
			TestTrue(TEXT("user content has placeholder world context"), UserContent.Contains(AgentWingman::Prompt::PlaceholderWorldContext));
		}

		const TArray<TSharedPtr<FJsonValue>>& Tools = Body->GetArrayField(TEXT("tools"));
		if (TestEqual(TEXT("tools count"), Tools.Num(), 1))
		{
			const TSharedPtr<FJsonObject> Function = Tools[0]->AsObject()->GetObjectField(TEXT("function"));
			TestEqual(TEXT("tool name"), Function->GetStringField(TEXT("name")), FString(AgentWingman::PlanSchema::ToolName));
		}
	}

	// 능력 플래그 켬
	{
		Profile.bSupportsToolChoice = true;
		Profile.bSupportsParallelToolCalls = true;
		Profile.ReasoningEffort = TEXT("low");

		const TSharedPtr<FJsonObject> Body = Format.BuildRequestObject(Profile, Request, Error);
		if (!TestTrue(TEXT("Body built (flags on)"), Body.IsValid()))
		{
			return false;
		}
		TestEqual(TEXT("tool_choice"), Body->GetStringField(TEXT("tool_choice")), FString(TEXT("auto")));
		TestFalse(TEXT("parallel_tool_calls false"), Body->GetBoolField(TEXT("parallel_tool_calls")));
		TestEqual(TEXT("reasoning_effort"), Body->GetStringField(TEXT("reasoning_effort")), FString(TEXT("low")));
	}

	// 잡담(M3.14): 같은 프로필이라도 행동 도구와 도구 옵션이 없고, 잡담용 지시를 쓴다.
	{
		FAIAgentProviderRequest Chat = Request;
		Chat.bChat = true;
		const TSharedPtr<FJsonObject> Body = Format.BuildRequestObject(Profile, Chat, Error);
		if (!TestTrue(TEXT("chat body built"), Body.IsValid()))
		{
			return false;
		}
		for (const TCHAR* Field : { TEXT("tools"), TEXT("tool_choice"), TEXT("parallel_tool_calls") })
		{
			TestFalse(FString::Printf(TEXT("chat has no %s"), Field), Body->HasField(Field));
		}
		const TArray<TSharedPtr<FJsonValue>>& Messages = Body->GetArrayField(TEXT("messages"));
		TestEqual(TEXT("chat messages"), Messages.Num(), 2);
		TestEqual(TEXT("chat prompt"), Messages[0]->AsObject()->GetStringField(TEXT("content")), AgentWingman::Prompt::GetChatPrompt());
		TestTrue(TEXT("chat text"), Messages[1]->AsObject()->GetStringField(TEXT("content")).EndsWith(TEXT("Player says: ") + Request.CommandText));

		// 적이 있는지 말로 적는다. 월드 컨텍스트를 만드는 함수의 실제 출력으로 본다. 명령에는 적지 않는다.
		auto LastContent = [&](const FAIAgentProviderRequest& Asked)
		{
			const TSharedPtr<FJsonObject> Built = Format.BuildRequestObject(Profile, Asked, Error);
			return Built.IsValid() ? Built->GetArrayField(TEXT("messages")).Last()->AsObject()->GetStringField(TEXT("content")) : FString();
		};
		AgentWingman::WorldContext::FEntry Enemy;
		Enemy.Id = TEXT("E1");
		Enemy.Kind = AgentWingman::WorldContext::KindEnemy;
		FAIAgentProviderRequest Asked = Chat;
		Asked.WorldContext = AgentWingman::WorldContext::BuildContextJson({});
		TestTrue(TEXT("no enemy is said"), LastContent(Asked).Contains(TEXT("\nKnown enemies: none, it is quiet.\n")));
		Asked.WorldContext = AgentWingman::WorldContext::BuildContextJson({ Enemy });
		TestTrue(TEXT("listed enemies only"), LastContent(Asked).Contains(TEXT("\nKnown enemies: only the ones listed above.\n")));
		Asked.bChat = false;
		TestFalse(TEXT("command has no enemy line"), LastContent(Asked).Contains(TEXT("Known enemies")));

		// 앞에 나눈 말은 지시와 지금 말 사이에 순서대로 들어간다. 명령 요청에는 넣지 않는다.
		Chat.ChatHistory = { { TEXT("Q1"), TEXT("A1") }, { TEXT("Q2"), TEXT("A2") } };
		const TSharedPtr<FJsonObject> WithHistory = Format.BuildRequestObject(Profile, Chat, Error);
		FAIAgentProviderRequest Command = Chat;
		Command.bChat = false;
		const TSharedPtr<FJsonObject> CommandBody = Format.BuildRequestObject(Profile, Command, Error);
		if (!TestTrue(TEXT("history bodies built"), WithHistory.IsValid() && CommandBody.IsValid()))
		{
			return false;
		}
		TArray<FString> Said;
		for (const TSharedPtr<FJsonValue>& Message : WithHistory->GetArrayField(TEXT("messages")))
		{
			Said.Add(Message->AsObject()->GetStringField(TEXT("role")) + TEXT(":") + Message->AsObject()->GetStringField(TEXT("content")));
		}
		TestEqual(TEXT("history messages"), Said.Num(), 6);
		TestEqual(TEXT("history order"), FString::Join(TArrayView<FString>(Said).Slice(1, FMath::Min(4, Said.Num() - 1)), TEXT("|")),
			FString(TEXT("user:Player says: Q1|assistant:A1|user:Player says: Q2|assistant:A2")));
		TestTrue(TEXT("current text is last"), Said.Last().EndsWith(TEXT("Player says: ") + Request.CommandText));
		TestEqual(TEXT("command has no history"), CommandBody->GetArrayField(TEXT("messages")).Num(), 2);

		// 설정으로 주제를 좁힌다.
		UAIAgentSettings* Settings = GetMutableDefault<UAIAgentSettings>();
		const TGuardValue<FString> Extra(Settings->ChatExtraPrompt, TEXT("Only talk about this match."));
		TestTrue(TEXT("extra prompt is appended"), AgentWingman::Prompt::GetChatPrompt().EndsWith(TEXT(" Only talk about this match.")));
	}

	// 로컬 호스트 판정(AgentWingman.AllowCloud=0일 때 원격 차단 근거)
	TestTrue(TEXT("localhost is local"), FAIAgentHttpProvider::IsLocalHostUrl(TEXT("http://localhost:11434/v1")));
	TestTrue(TEXT("127.0.0.1 is local"), FAIAgentHttpProvider::IsLocalHostUrl(TEXT("http://127.0.0.1:1234/v1")));
	TestFalse(TEXT("googleapis is remote"), FAIAgentHttpProvider::IsLocalHostUrl(TEXT("https://generativelanguage.googleapis.com/v1beta/openai")));
	TestTrue(TEXT("[::1] is local"), FAIAgentHttpProvider::IsLocalHostUrl(TEXT("http://[::1]:11434/v1")));
	TestTrue(TEXT("LOCALHOST without port is local"), FAIAgentHttpProvider::IsLocalHostUrl(TEXT("http://LOCALHOST/v1")));
	TestFalse(TEXT("localhost.example.com is remote"), FAIAgentHttpProvider::IsLocalHostUrl(TEXT("http://localhost.example.com/v1")));
	TestFalse(TEXT("localhost in path is remote"), FAIAgentHttpProvider::IsLocalHostUrl(TEXT("http://evil.example.com/localhost:11434")));
	TestFalse(TEXT("localhost as userinfo is remote"), FAIAgentHttpProvider::IsLocalHostUrl(TEXT("http://localhost@evil.example.com/v1")));
	TestFalse(TEXT("127.0.0.1:80 as userinfo is remote"), FAIAgentHttpProvider::IsLocalHostUrl(TEXT("http://127.0.0.1:80@evil.example.com/v1")));
	TestFalse(TEXT("[::1] as userinfo is remote"), FAIAgentHttpProvider::IsLocalHostUrl(TEXT("http://[::1]:80@evil.example.com/v1")));
	TestFalse(TEXT("backslash is remote"), FAIAgentHttpProvider::IsLocalHostUrl(TEXT("http://127.0.0.1:80\\evil.example.com/v1")));

	// 형식 팩토리: Responses는 자리만(구현 없음 -> nullptr)
	TestTrue(TEXT("ChatCompletions format exists"), IAIAgentWireFormat::Create(EAIAgentWireFormat::ChatCompletions).IsValid());
	TestFalse(TEXT("Responses format not implemented"), IAIAgentWireFormat::Create(EAIAgentWireFormat::Responses).IsValid());

	return true;
}

// M3.5: 클라우드로 나가기 전의 두 문(AllowCloud, 키)이 요청을 만들지 않고 막는지. 주소는 없는 도메인이라 문이 뚫려도 실제 공급자로는 가지 않는다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentProviderCloudGuardTest, "AgentWingman.Provider.CloudGuard",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentProviderCloudGuardTest::RunTest(const FString& Parameters)
{
	IConsoleVariable* AllowCloud = IConsoleManager::Get().FindConsoleVariable(TEXT("AgentWingman.AllowCloud"));
	if (!TestNotNull(TEXT("AllowCloud exists"), AllowCloud))
	{
		return false;
	}
	TestEqual(TEXT("AllowCloud default"), AllowCloud->GetDefaultValue(), FString(TEXT("false")));

	FAIAgentProviderProfile Profile;
	Profile.Name = TEXT("Test");
	Profile.BaseUrl = TEXT("https://agentwingman.invalid/v1");
	Profile.Model = TEXT("test-model");
	Profile.ApiKeyEnvVar = TEXT("AGENTWINGMAN_TEST_UNSET");
	const TSharedRef<FAIAgentHttpProvider> Provider = MakeShared<FAIAgentHttpProvider>(Profile, MakeShared<FAIAgentChatCompletionsFormat>());

	FAIAgentProviderRequest Request;
	Request.CommandText = TEXT("test");
	const FString OldValue = AllowCloud->GetString();
	FAIAgentProviderResult Failure;

	AllowCloud->SetWithCurrentPriority(TEXT("0"));
	TestFalse(TEXT("blocked: not started"), Provider->StartRequest(1, Request, FAIAgentProviderCompleteDelegate(), Failure));
	TestEqual(TEXT("blocked: reason"), FString(LexToString(Failure.Failure)), FString(TEXT("CloudBlocked")));

	AllowCloud->SetWithCurrentPriority(TEXT("1"));
	TestFalse(TEXT("no key: not started"), Provider->StartRequest(2, Request, FAIAgentProviderCompleteDelegate(), Failure));
	TestEqual(TEXT("no key: reason"), FString(LexToString(Failure.Failure)), FString(TEXT("MissingApiKey")));
	AllowCloud->SetWithCurrentPriority(*OldValue);

	// 플러그인 ini: 기본 공급자는 Gemini(M3.5 측정 뒤 결정)이고, 클라우드 프로필은 모두 키를 요구한다. 위의 AllowCloud 기본값이 꺼져 있어 켜기 전에는 나가지 않는다.
	const UAIAgentSettings* Settings = GetDefault<UAIAgentSettings>();
	TestEqual(TEXT("active profile"), Settings->ActiveProfile.ToString(), FString(TEXT("Gemini")));
	for (const TCHAR* Name : { TEXT("Gemini"), TEXT("Claude"), TEXT("OpenAI") })
	{
		const FAIAgentProviderProfile* Cloud = Settings->FindProfile(Name);
		if (TestNotNull(FString::Printf(TEXT("%s profile"), Name), Cloud))
		{
			TestFalse(FString::Printf(TEXT("%s is remote"), Name), FAIAgentHttpProvider::IsLocalHostUrl(Cloud->BaseUrl));
			TestFalse(FString::Printf(TEXT("%s needs a key"), Name), Cloud->ApiKeyEnvVar.IsEmpty());
			TestFalse(FString::Printf(TEXT("%s has a model"), Name), Cloud->Model.IsEmpty());
		}
	}
	// 직접 띄우는 서버(M3.9): 기본 주소는 이 PC라 AllowCloud 없이 되고 키도 없다.
	for (const TCHAR* Name : { TEXT("Local"), TEXT("vLLM") })
	{
		const FAIAgentProviderProfile* Own = Settings->FindProfile(Name);
		if (TestNotNull(FString::Printf(TEXT("%s profile"), Name), Own))
		{
			TestTrue(FString::Printf(TEXT("%s is this PC"), Name), FAIAgentHttpProvider::IsLocalHostUrl(Own->BaseUrl));
			TestTrue(FString::Printf(TEXT("%s needs no key"), Name), Own->ApiKeyEnvVar.IsEmpty());
			TestFalse(FString::Printf(TEXT("%s has a model"), Name), Own->Model.IsEmpty());
		}
	}
	return true;
}

// M3.6: 시스템 지시가 코드의 종류·어빌리티와 어긋나지 않는지. 목록에 항목을 더하고 지시문을 빠뜨리면 여기서 드러난다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentProviderPromptTest, "AgentWingman.Provider.Prompt",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentProviderPromptTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::WorldContext;

	const FString Prompt = AgentWingman::Prompt::GetSystemPrompt();
	for (const TCHAR* Kind : { KindPlayer, KindWingman, KindControlPoint, KindEnemy })
	{
		TestTrue(FString::Printf(TEXT("prompt names kind %s"), Kind), Prompt.Contains(Kind, ESearchCase::CaseSensitive));
	}
	for (const TCHAR* Action : { MoveToTargetAction, HoldPositionAction, CastAbilityAction, FollowTargetAction })
	{
		TestTrue(FString::Printf(TEXT("prompt names action %s"), Action), Prompt.Contains(Action, ESearchCase::CaseSensitive));
	}
	TestNotNull(TEXT("Grenade is an allowed ability"), AgentWingman::Abilities::FindRule(TEXT("Grenade")));
	TestTrue(TEXT("prompt names the ability"), Prompt.Contains(TEXT("abilityId Grenade"), ESearchCase::CaseSensitive));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
