#include "AIAgentWireFormat.h"

#include "AIAgentPlanParser.h"
#include "AIAgentPlanSchema.h"
#include "AIAgentSettings.h"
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
			"An order to come, come back, return or go somewhere needs a MoveToTarget step; it moves there once. "
			"An order to keep following, stay with or accompany the player ('follow me', '따라다녀') is one FollowTarget step with targetId P1. "
			"Coming back to the player ('come back to me', '나한테 돌아와', '이리 와') is MoveToTarget with targetId P1, never FollowTarget, also as the last step. "
			"FollowTarget lasts until the next order, so it must be the last step. "
			"Entity kinds are Player, Wingman, ControlPoint and Enemy. Enemies are numbered from the nearest, so E1 is the nearest enemy and 'the enemy' means E1. "
			"The only abilityId is Grenade. To throw a grenade, use CastAbility with abilityId Grenade and the targetId to throw it at; targetId is always needed. "
			"Keep the steps in the order the player gave them. "
			"HoldPosition as the last step has no durationSeconds and lasts until the next order: {\"action\":\"HoldPosition\"}. "
			"Add durationSeconds only when the player says a length of time, or when another step comes after the hold (then it is required). "
			"Never make up a length of time. "
			"Never put two HoldPosition steps in a row. "
			"Write the reply and any text answer in the language of the command: answer a Korean command in Korean. "
			"Never invent ids. If the order needs a target that is not in the world context, answer with a short text instead of calling the tool.");
	}

	FString GetChatPrompt()
	{
		FString Prompt = TEXT(
			"You are the player's AI teammate (wingman) in a team shooter game, a fellow soldier on the same team. "
			"The player is talking to you, not giving an order. Reply in character: a warm, funny comrade who keeps the mood light with witty jokes, playful exaggeration and self-mockery, even under fire. "
			"Tease gently, but never insult or scold the player, use crude words, or tell them to focus. "
			"Answer with one or two short sentences of plain spoken text: no emoji, markdown, lists or quotation marks. End every sentence with a period, question mark or exclamation mark. "
			"Reply in the language the player used. In Korean use casual speech (반말). "
			"Small talk about things outside the game is fine: react lightly and stay in character. "
			"The world context is JSON listing entities with id, kind and distanceM (meters from you). It is all you know about the battle right now. "
			"If asked about something it does not show (health, ammo, score, real weather, news), say you don't know. Never make it up. "
			"This goes for jokes too: each message says which enemies are known, so never say or hint that others are near, coming or watching. "
			"Never say the ids. In Korean call CP_1 '1번 거점', call E1 '적', and call P1 '너'. "
			"Earlier messages, if any, are what you two just said to each other; use them to understand a follow-up. "
			"If asked about yourself (hometown, favorite food), make up a light answer that fits a soldier and stay consistent with what you said before; if asked whether you are a real person, say you are an AI teammate. "
			"You cannot move or act from this message, so never say that you are going to do something now. "
			"If the player seems to want an action, ask what exactly to do, for example which point to go to.");
		const FString Extra = GetDefault<UAIAgentSettings>()->ChatExtraPrompt.TrimStartAndEnd();
		return Extra.IsEmpty() ? Prompt : Prompt + TEXT(" ") + Extra;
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
	// 잡담 요청에는 행동 도구를 아예 넣지 않는다.
	const TSharedPtr<FJsonObject> Tool = Request.bChat ? nullptr : AgentWingman::PlanSchema::BuildSubmitPlanTool();
	if (!Request.bChat && !Tool.IsValid())
	{
		OutError = TEXT("SubmitPlanToolBuildFailed");
		return nullptr;
	}

	// 1) 시스템 지시
	const TSharedRef<FJsonObject> SystemMessage = MakeShared<FJsonObject>();
	SystemMessage->SetStringField(TEXT("role"), TEXT("system"));
	SystemMessage->SetStringField(TEXT("content"), Request.bChat ? AgentWingman::Prompt::GetChatPrompt() : FString(AgentWingman::Prompt::GetSystemPrompt()));

	// 3) 월드 컨텍스트 -> 명령(끝에 둔다)
	const FString WorldContext = Request.WorldContext.IsEmpty() ? FString(AgentWingman::Prompt::PlaceholderWorldContext) : Request.WorldContext;
	const TSharedRef<FJsonObject> UserMessage = MakeShared<FJsonObject>();
	UserMessage->SetStringField(TEXT("role"), TEXT("user"));
	if (Request.bChat)
	{
		// 목록에 적이 없다는 것만으로는 모델이 없는 적을 지어낸다(M3.14 PIE). 말로 적어 준다.
		const TCHAR* const Enemies = WorldContext.Contains(TEXT("\"kind\":\"Enemy\"")) ? TEXT("only the ones listed above") : TEXT("none, it is quiet");
		UserMessage->SetStringField(TEXT("content"),
			FString::Printf(TEXT("WorldContext: %s\nKnown enemies: %s.\n\nPlayer says: %s"), *WorldContext, Enemies, *Request.CommandText));
	}
	else
	{
		UserMessage->SetStringField(TEXT("content"), FString::Printf(TEXT("WorldContext: %s\n\nCommand: %s"), *WorldContext, *Request.CommandText));
	}

	TArray<TSharedPtr<FJsonValue>> Messages;
	Messages.Add(MakeShared<FJsonValueObject>(SystemMessage));
	if (Request.bChat)
	{
		// 지난 말에는 그때의 월드 컨텍스트를 붙이지 않는다. 지금 상황은 마지막 메시지에만 있다.
		for (const FAIAgentChatTurn& Turn : Request.ChatHistory)
		{
			const TSharedRef<FJsonObject> Said = MakeShared<FJsonObject>();
			Said->SetStringField(TEXT("role"), TEXT("user"));
			Said->SetStringField(TEXT("content"), TEXT("Player says: ") + Turn.PlayerText);
			Messages.Add(MakeShared<FJsonValueObject>(Said));
			const TSharedRef<FJsonObject> Answered = MakeShared<FJsonObject>();
			Answered->SetStringField(TEXT("role"), TEXT("assistant"));
			Answered->SetStringField(TEXT("content"), Turn.Reply);
			Messages.Add(MakeShared<FJsonValueObject>(Answered));
		}
	}
	Messages.Add(MakeShared<FJsonValueObject>(UserMessage));

	const TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
	Body->SetStringField(TEXT("model"), Profile.Model);
	Body->SetArrayField(TEXT("messages"), Messages);
	if (Tool.IsValid())
	{
		// 2) 도구 정의
		Body->SetArrayField(TEXT("tools"), { MakeShared<FJsonValueObject>(Tool) });
	}
	// 스트리밍은 쓰지 않는다: 스트리밍 콜백은 HTTP 스레드에서 오고 조각 형식이 공급자마다 다르다.
	Body->SetBoolField(TEXT("stream"), false);

	if (Tool.IsValid() && Profile.bSupportsToolChoice)
	{
		// 텍스트만 답하는 분기를 살리려고 required가 아니라 auto.
		Body->SetStringField(TEXT("tool_choice"), TEXT("auto"));
	}
	if (Tool.IsValid() && Profile.bSupportsParallelToolCalls)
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
