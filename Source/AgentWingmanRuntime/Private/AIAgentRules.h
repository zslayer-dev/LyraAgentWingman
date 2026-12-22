// 규칙 빠른 경로(M2.3, M2 결정 2026-12-21 "체감 지연").
// 정규화한 명령이 규칙 표와 정확히 같으면 LLM 없이 같은 계획 구조체(FAIAgentPlan)를 만든다. 검증·실행은 LLM 계획과 같은 길을 탄다.
// 월드에 기대지 않는 순수 함수만 둔다(AgentWingman.Rules.* 테스트).

#pragma once

#include "CoreMinimal.h"
#include "AIAgentPlanTypes.h"

namespace AgentWingman::Rules
{
	/** CVar AgentWingman.Rules. 0이면 규칙을 보지 않고 전부 공급자로 보낸다. */
	bool IsEnabled();

	/**
	 * 규칙 표에서 찾는다. 정규화는 녹화 ID와 같다(공백 정리·소문자, AgentWingman::Recording::NormalizeCommand). 문장부호는 지우지 않는다("따라와!"는 LLM으로).
	 * @return 맞으면 true와 OutPlan(MoveToTarget P1 한 단계). "따라와"도 지금 있는 곳으로 한 번 오는 이동이다(계속 따라다니기는 M3 이후).
	 */
	bool TryMatch(const FString& CommandText, FAIAgentPlan& OutPlan);

	/**
	 * 늦게 온 계획인지: 더 새로운 요청이 이미 이동을 시작했으면 true. 그 이동이 끝났어도 true다.
	 * 규칙 명령은 바로 실행되므로, 먼저 보낸 LLM 요청의 답이 나중에 와서 새 이동을 덮어쓰지 않게 한다.
	 */
	bool IsSuperseded(int32 RequestId, int32 LastMoveRequestId);
}
