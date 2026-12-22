// JSONL 측정 로그(M1.3): 요청 하나에 한 줄. M2.3부터 이동이 끝날 때 "event":"move" 줄을 따로 쓴다(event가 없으면 요청 줄).
// M4 가드레일·M9 측정이 이 파일을 읽는다.
// 위치: Saved/AgentWingman/Metrics/metrics_<YYYYMMDD>.jsonl (UTC 날짜). CVar AgentWingman.Metrics=0이면 쓰지 않는다.
// 키·헤더는 넣지 않는다. 명령 문장은 넣는다(로컬 파일, 분석용).

#pragma once

#include "CoreMinimal.h"
#include "AIAgentProviderTypes.h"

namespace AgentWingman::Metrics
{
	/** 로그·측정의 Provider= 값 중 프로필이 아닌 것. */
	inline const TCHAR* const MockProviderName = TEXT("Mock");
	inline const TCHAR* const RuleProviderName = TEXT("Rule");

	struct FEntry
	{
		int32 RequestId = 0;
		/** 로그의 Provider= 값(Mock, Rule 또는 프로필 이름). */
		FString Provider;
		FString Profile;
		/** 결과에 모델이 없을 때(즉시 실패) 쓸 프로필 모델. */
		FString FallbackModel;
		FString FallbackReasoningEffort;
		FString ScenarioId;
		FString CommandText;
		/** 추정: 같은 모델의 첫 요청이거나 마지막 완료 뒤 ColdGapSeconds를 넘겼다(Ollama keep_alive 기본 5분). */
		bool bColdGuess = false;
		/** 명령 접수부터 결과까지(게임 스레드 시각). */
		double WallSeconds = 0.0;
		/** 명령 접수부터 첫 반응까지(ms, M2.3). 음수면 모름. */
		double AckMs = -1.0;
	};

	/** 이동 하나의 결과(M2.3). 시간은 모두 명령 접수 기준(ms). */
	struct FMoveEntry
	{
		int32 RequestId = 0;
		FString TargetId;
		double MoveStartMs = -1.0;
		double MoveEndMs = -1.0;
		/** "Move %d finished: Result=" 로그와 같은 값. */
		FString Result;
	};

	/** cold 추정 기준(초). */
	inline constexpr double ColdGapSeconds = 300.0;

	bool IsEnabled();

	/** 공급자 라벨과 프로필 값을 채운다. Mock·Rule은 프로필이 아니라 profile을 비우고, Rule은 모델도 비운다(직전 LLM 모델이 섞이지 않게). */
	void SetProvider(FEntry& Entry, const FString& Label, const FString& ProfileModel, const FString& ProfileReasoningEffort);

	/** 한 줄 JSON(줄바꿈 없음). 테스트용으로 분리. */
	FString MakeLine(const FEntry& Entry, const FAIAgentProviderResult& Result);

	/** 응답 본문의 usage에서 토큰 수를 읽는다. 없으면 -1. */
	void ReadUsage(const FString& ResponseBody, int32& OutPromptTokens, int32& OutCompletionTokens, int32& OutCachedTokens);

	/** 오늘 파일 끝에 한 줄 붙인다. 실패하면 경고 로그. */
	void Append(const FEntry& Entry, const FAIAgentProviderResult& Result);

	/** 이동 줄. 같은 파일에서 바로 앞의 같은 requestId 요청 줄과 짝이다(requestId는 PIE마다 1부터). */
	FString MakeMoveLine(const FMoveEntry& Entry);
	void AppendMove(const FMoveEntry& Entry);

	FString GetMetricsDir();
}
