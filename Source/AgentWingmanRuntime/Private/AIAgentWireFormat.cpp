#include "AIAgentWireFormat.h"

#include "AIAgentPlanParser.h"
#include "AIAgentPlanSchema.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

namespace AgentWingman::Prompt
{
	const TCHAR* GetSystemPrompt()
	{
		// 정적 문자열만 둔다(동적 내용은 user 메시지 끝).
		return TEXT(
			"You are an AI teammate (wingman) of the player in a team shooter game. "
			"The player gives orders in natural language, in any language. "
			"If the message is an order, call the submit_plan tool exactly once: a short reply to the player and the steps in execution order. "
			"If the message is not an order (small talk or a question), answer with a short text and do not call any tool. "
			"The world context is JSON listing entities with id, kind and distanceM (meters from you). "
			"For targetId, use only ids that appear in the world context, exactly as written (for example P1 is the player who gave the order). "
			"'me', 'here' and 'my position' mean P1. W1 is yourself: never use it as a target. "
			"An order to come, go or follow needs at least one MoveToTarget step. "
			"Never invent ids. If the order needs a target that is not in the world context, answer with a short text instead of calling the tool.");
	}
}

TSharedPtr<IAIAgentWireFormat> IAIAgentWireFormat::Create(EAIAgentWireFormat Format)
{
	switch (Format)
	{
	case EAIAgentWireFormat::ChatCompletions:
		return MakeShared<FAIAgentChatCompletionsFormat>();
	case EAIAgentWireFormat::Responses:
	default:
		// Responses는 자리만 둔다(M1 결정 2026-12-10). 구현은 필요할 때(M7 이후).
		return nullptr;
	}
}

FString FAIAgentChatCompletionsFormat::GetEndpointPath() const
{
	return TEXT("/chat/completions");
}

TSharedPtr<FJsonObject> FAIAgentChatCompletionsFormat::BuildRequestObject(const FAIAgentProviderProfile& Profile,
	const FAIAgentProviderRequest& Request, FString& OutError) const
{
	const TSharedPtr<FJsonObject> Tool = AgentWingman::PlanSchema::BuildSubmitPlanTool();
	if (!Tool.IsValid())
	{
		OutError = TEXT("SubmitPlanToolBuildFailed");
		return nullptr;
	}

	// 1) 시스템 지시
	const TSharedRef<FJsonObject> SystemMessage = MakeShared<FJsonObject>();
	SystemMessage->SetStringField(TEXT("role"), TEXT("system"));
	SystemMessage->SetStringField(TEXT("content"), AgentWingman::Prompt::GetSystemPrompt());

	// 3) 월드 컨텍스트 -> 명령(끝에 둔다)
	const FString WorldContext = Request.WorldContext.IsEmpty() ? FString(AgentWingman::Prompt::PlaceholderWorldContext) : Request.WorldContext;
	const TSharedRef<FJsonObject> UserMessage = MakeShared<FJsonObject>();
	UserMessage->SetStringField(TEXT("role"), TEXT("user"));
	UserMessage->SetStringField(TEXT("content"),
		FString::Printf(TEXT("WorldContext: %s\n\nCommand: %s"), *WorldContext, *Request.CommandText));

	TArray<TSharedPtr<FJsonValue>> Messages;
	Messages.Add(MakeShared<FJsonValueObject>(SystemMessage));
	Messages.Add(MakeShared<FJsonValueObject>(UserMessage));

	// 2) 도구 정의
	TArray<TSharedPtr<FJsonValue>> Tools;
	Tools.Add(MakeShared<FJsonValueObject>(Tool));

	const TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
	Body->SetStringField(TEXT("model"), Profile.Model);
	Body->SetArrayField(TEXT("messages"), Messages);
	Body->SetArrayField(TEXT("tools"), Tools);
	// 스트리밍은 쓰지 않는다: 스트리밍 콜백은 HTTP 스레드에서 오고 조각 형식이 공급자마다 다르다.
	Body->SetBoolField(TEXT("stream"), false);

	if (Profile.bSupportsToolChoice)
	{
		// 텍스트만 답하는 분기를 살리려고 required가 아니라 auto.
		Body->SetStringField(TEXT("tool_choice"), TEXT("auto"));
	}
	if (Profile.bSupportsParallelToolCalls)
	{
		Body->SetBoolField(TEXT("parallel_tool_calls"), false);
	}
	if (!Profile.ReasoningEffort.IsEmpty())
	{
		Body->SetStringField(TEXT("reasoning_effort"), Profile.ReasoningEffort);
	}

	return Body;
}

bool FAIAgentChatCompletionsFormat::BuildRequestBody(const FAIAgentProviderProfile& Profile, const FAIAgentProviderRequest& Request,
	FString& OutBody, FString& OutError) const
{
	const TSharedPtr<FJsonObject> Body = BuildRequestObject(Profile, Request, OutError);
	if (!Body.IsValid())
	{
		return false;
	}

	OutBody = AgentWingman::PlanSchema::JsonObjectToCondensedString(Body.ToSharedRef());
	return true;
}

FAIAgentParseResult FAIAgentChatCompletionsFormat::ParseResponseBody(const FString& ResponseBody) const
{
	return AgentWingman::PlanParser::ParseChatCompletionResponse(ResponseBody);
}
