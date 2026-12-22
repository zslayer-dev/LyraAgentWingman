// LLM 응답 -> FAIAgentParseResult. 형식 어댑터(M1.2)와 녹화 재생(M1.3)이 같은 함수를 쓴다.
// 실패 이유 코드 목록은 AIAgentPlanParser.cpp 머리 주석.

#pragma once

#include "CoreMinimal.h"
#include "AIAgentPlanTypes.h"

class FJsonObject;

namespace AgentWingman::PlanParser
{
	/**
	 * Chat Completions 응답 본문 전체를 해석한다.
	 * choices[0].message에서 tool_calls(submit_plan 하나)를 찾고, 없으면 content를 "텍스트만"으로 돌려준다.
	 * 실패하면 LogAgentWingman에 "Plan parse failed: Reason=<코드>"를 찍는다.
	 */
	AGENTWINGMANRUNTIME_API FAIAgentParseResult ParseChatCompletionResponse(const FString& ResponseBody);

	/**
	 * submit_plan 인자 JSON 문자열(tool_calls[].function.arguments)을 해석하고 구조 검증까지 한다.
	 * 성공하면 Outcome == Plan. 로그는 찍지 않는다(호출한 쪽이 찍음).
	 */
	AGENTWINGMANRUNTIME_API FAIAgentParseResult ParseSubmitPlanArguments(const FString& ArgumentsJson);

	/** 이미 객체로 받은 인자(일부 공급자는 arguments를 객체로 준다)를 해석한다. */
	AGENTWINGMANRUNTIME_API FAIAgentParseResult ParseSubmitPlanArgumentsObject(const TSharedRef<FJsonObject>& ArgumentsObject);

	/**
	 * 구조체로 바뀐 계획의 구조 검증: 단계 수 상한, 허용 Action, 행동별 필수 필드, 문자열 길이, 지속 시간 범위.
	 * 대상 ID가 월드에 있는지는 M2(월드 컨텍스트)에서 따로 본다.
	 * @return 통과하면 true. 실패하면 OutReason에 이유 코드.
	 */
	AGENTWINGMANRUNTIME_API bool ValidatePlan(const FAIAgentPlan& Plan, FString& OutReason);
}
