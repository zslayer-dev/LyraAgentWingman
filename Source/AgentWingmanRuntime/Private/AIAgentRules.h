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
	 * 멈춤 명령만 느낌표가 붙은 것도 표에 있다("멈춰!").
	 * - "따라와": MoveToTarget(P1). 지금 있는 곳으로 한 번 오는 이동이다.
	 * - "따라다녀", "follow me": FollowTarget(P1). 새 명령이나 "멈춰"까지 계속 따라다닌다(M3.8).
	 * - "1번 거점으로 가"(1~3): MoveToTarget(CP_n)
	 * - "여기 지켜": HoldPosition(P1). 플레이어가 있는 곳으로 가서 지킨다(LLM 지시문의 'here'와 같은 뜻).
	 * - "멈춰": HoldPosition(대상 없음). 지금 자리를 지킨다.
	 * @param bOutStop 멈춤 명령이면 true. 부른 쪽이 응답을 기다리는 앞 명령을 버린다.
	 * @return 맞으면 true와 OutPlan(한 단계).
	 */
	bool TryMatch(const FString& CommandText, FAIAgentPlan& OutPlan, bool* bOutStop = nullptr);

	/**
	 * 음성 인식이 살짝 다르게 들은 짧은 명령을 찾는다(M3.13). 글로 친 명령에는 쓰지 않는다.
	 * 띄어쓰기와 첫소리의 센소리·거센소리(ㄷㄸㅌ 등)를 구별하지 않고, 자음·모음 하나까지만 다른 한국어 규칙 문장을 돌려준다. 예: "따라봐", "더라와" -> "따라와".
	 * 거점 번호가 든 규칙은 보지 않는다. 한글이 아닌 글자가 있거나 서로 다른 행동에 함께 가까우면 빈 글이다.
	 */
	FString FindSimilarPhrase(const FString& Text);

	/**
	 * 늦게 온 계획인지: 더 새로운 요청의 계획이 이미 시작됐으면 true. 그 계획이 끝났어도 true다.
	 * 규칙 명령은 바로 실행되므로, 먼저 보낸 LLM 요청의 답이 나중에 와서 새 계획을 덮어쓰지 않게 한다.
	 */
	bool IsSuperseded(int32 RequestId, int32 LastPlanRequestId);
}
