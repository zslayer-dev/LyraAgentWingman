// M1.2 자동화 테스트: AgentWingman.Provider.*
// 네트워크를 쓰지 않는다. Chat Completions 요청 본문 모양과 로컬 호스트 판정만 본다.

#include "AIAgentHttpProvider.h"
#include "AIAgentPlanSchema.h"
#include "AIAgentWireFormat.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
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

	// 로컬 호스트 판정(AgentWingman.AllowCloud=0일 때 원격 차단 근거)
	TestTrue(TEXT("localhost is local"), FAIAgentHttpProvider::IsLocalHostUrl(TEXT("http://localhost:11434/v1")));
	TestTrue(TEXT("127.0.0.1 is local"), FAIAgentHttpProvider::IsLocalHostUrl(TEXT("http://127.0.0.1:1234/v1")));
	TestFalse(TEXT("googleapis is remote"), FAIAgentHttpProvider::IsLocalHostUrl(TEXT("https://generativelanguage.googleapis.com/v1beta/openai")));
	TestTrue(TEXT("[::1] is local"), FAIAgentHttpProvider::IsLocalHostUrl(TEXT("http://[::1]:11434/v1")));
	TestTrue(TEXT("LOCALHOST without port is local"), FAIAgentHttpProvider::IsLocalHostUrl(TEXT("http://LOCALHOST/v1")));
	TestFalse(TEXT("localhost.example.com is remote"), FAIAgentHttpProvider::IsLocalHostUrl(TEXT("http://localhost.example.com/v1")));
	TestFalse(TEXT("localhost in path is remote"), FAIAgentHttpProvider::IsLocalHostUrl(TEXT("http://evil.example.com/localhost:11434")));
	TestFalse(TEXT("localhost as userinfo is remote"), FAIAgentHttpProvider::IsLocalHostUrl(TEXT("http://localhost@evil.example.com/v1")));

	// 형식 팩토리: Responses는 자리만(구현 없음 -> nullptr)
	TestTrue(TEXT("ChatCompletions format exists"), IAIAgentWireFormat::Create(EAIAgentWireFormat::ChatCompletions).IsValid());
	TestFalse(TEXT("Responses format not implemented"), IAIAgentWireFormat::Create(EAIAgentWireFormat::Responses).IsValid());

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
