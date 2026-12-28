// 형식 어댑터: 요청 본문 만들기 / 응답 본문 -> FAIAgentParseResult (M1 결정 2026-12-10).
// 상태가 없고 게임 스레드에서만 쓴다. 구현은 Chat Completions 하나. Responses는 enum 값만 두고 구현하지 않는다.

#pragma once

#include "CoreMinimal.h"
#include "AIAgentProviderTypes.h"

class FJsonObject;

class AGENTWINGMANRUNTIME_API IAIAgentWireFormat
{
public:
	virtual ~IAIAgentWireFormat() = default;

	/** BaseUrl 뒤에 붙일 경로(예: "/chat/completions"). */
	virtual FString GetEndpointPath() const = 0;

	/**
	 * 요청 본문(JSON)을 만든다. 순서: 시스템 지시 -> 도구 정의 -> 월드 컨텍스트·명령(캐싱 대비).
	 * @return 실패하면 false와 OutError.
	 */
	virtual bool BuildRequestBody(const FAIAgentProviderProfile& Profile, const FAIAgentProviderRequest& Request,
		FString& OutBody, FString& OutError) const = 0;

	/** 2xx 응답 본문을 해석한다. */
	virtual FAIAgentParseResult ParseResponseBody(const FString& ResponseBody) const = 0;

	/** 형식에 맞는 어댑터를 만든다. 구현이 없으면(Responses) nullptr. */
	static TSharedPtr<IAIAgentWireFormat> Create(EAIAgentWireFormat Format);
};

/** OpenAI Chat Completions 형식. 응답 해석은 M1.1 파서(AgentWingman::PlanParser::ParseChatCompletionResponse). */
class AGENTWINGMANRUNTIME_API FAIAgentChatCompletionsFormat : public IAIAgentWireFormat
{
public:
	virtual FString GetEndpointPath() const override;
	virtual bool BuildRequestBody(const FAIAgentProviderProfile& Profile, const FAIAgentProviderRequest& Request,
		FString& OutBody, FString& OutError) const override;
	virtual FAIAgentParseResult ParseResponseBody(const FString& ResponseBody) const override;

	/** 요청 본문 객체(테스트용으로 공개). 실패하면 nullptr. */
	TSharedPtr<FJsonObject> BuildRequestObject(const FAIAgentProviderProfile& Profile, const FAIAgentProviderRequest& Request,
		FString& OutError) const;
};

namespace AgentWingman::Prompt
{
	/** M1용 시스템 지시(영문). 문구 다듬기는 M4. */
	AGENTWINGMANRUNTIME_API const TCHAR* GetSystemPrompt();

	/** 잡담용 시스템 지시(M3.14). 설정의 ChatExtraPrompt를 끝에 붙인다. */
	AGENTWINGMANRUNTIME_API FString GetChatPrompt();

	/** 컨텍스트가 비었을 때 쓰는 고정 문자열(M1, 테스트). M2.2부터 GameState 컴포넌트가 JSON을 채운다. */
	inline const TCHAR* const PlaceholderWorldContext = TEXT("(none in M1)");
}
