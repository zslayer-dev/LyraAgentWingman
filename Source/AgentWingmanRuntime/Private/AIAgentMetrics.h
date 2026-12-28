// JSONL 측정 로그(M1.3): 요청 하나에 한 줄. M2.3부터 이동이 끝날 때 "event":"move" 줄, M3.1부터 큐 단계가 끝날 때 "event":"step" 줄, M3.13부터 음성 입력마다 "event":"voice" 줄을 따로 쓴다(event가 없으면 요청 줄).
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
	/** 콘솔 AgentWingman.Debug.Plan으로 넣은 계획(M3.1). */
	inline const TCHAR* const DebugProviderName = TEXT("Debug");

	struct FEntry
	{
		int32 RequestId = 0;
		/** 로그의 Provider= 값(Mock, Rule, Debug 또는 프로필 이름). */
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
		/** 그 이동 단계의 "Step %d/%d finished: Result=" 로그와 같은 값. */
		FString Result;
	};

	/** 큐 단계 하나의 결과(M3.1). 이동 단계는 move 줄도 따로 남는다. 시간은 명령 접수 기준(ms). */
	struct FStepEntry
	{
		int32 RequestId = 0;
		/** 1부터. "Step %d/%d" 로그의 뒤 번호와 같다. */
		int32 StepNumber = 0;
		FString Action;
		double StepStartMs = -1.0;
		double StepEndMs = -1.0;
		FString Result;
	};

	/** cold 추정 기준(초). */
	inline constexpr double ColdGapSeconds = 300.0;

	bool IsEnabled();

	/** 공급자 라벨과 프로필 값을 채운다. Mock·Rule·Debug는 프로필이 아니라 profile을 비우고, Rule·Debug는 모델도 비운다(직전 LLM 모델이 섞이지 않게). */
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

	/** 단계 줄. 요청 줄과 짝짓는 방법은 이동 줄과 같다. */
	FString MakeStepLine(const FStepEntry& Entry);
	void AppendStep(const FStepEntry& Entry);

	/** 음성 입력 하나의 결과(M3.13). 소리는 남기지 않는다. 시간은 ms, 음수면 그 단계까지 가지 않았다. */
	struct FVoiceEntry
	{
		int32 VoiceId = 0;
		/** 명령으로 보냈으면 그 요청 ID, 아니면 0. 첫 행동까지의 시간은 같은 requestId의 step 줄에서 더한다. */
		int32 RequestId = 0;
		/** 키를 누른 뒤 마이크를 여는 호출이 돌아올 때까지, 첫 소리가 들어올 때까지. */
		double OpenMs = -1.0;
		double FirstAudioMs = -1.0;
		double RecordMs = -1.0;
		/** 녹음 끝부터 WAV가 될 때까지(말소리 검사 포함). */
		double ConvertMs = -1.0;
		double HttpMs = -1.0;
		/** 녹음 끝부터 글을 받을 때까지, 명령으로 접수될 때까지. */
		double TextMs = -1.0;
		double CommandMs = -1.0;
		FString Result;
		/** 인식기가 준 글과 다듬은 글. */
		FString RawText;
		FString Text;
		/** 말한 길이. 이에 비해 글이 길어 다시 인식했으면 처음 받은 글(아니면 빈 글). */
		int32 SpanMs = -1;
		FString FirstText;
	};
	FString MakeVoiceLine(const FVoiceEntry& Entry);
	void AppendVoice(const FVoiceEntry& Entry);

	/** 동료의 대답 하나를 말한 결과(M3.14). 시간은 ms, 음수면 그 단계까지 가지 않았다. */
	struct FSpeechEntry
	{
		int32 SpeechId = 0;
		int32 RequestId = 0;
		/** 대답이 정해진 뒤 합성 서버의 답이 올 때까지, 재생을 시작할 때까지. */
		double HttpMs = -1.0;
		double ReadyMs = -1.0;
		/** 명령을 받은 때, 대답이 정해진 때부터 오디오 렌더 스레드가 첫 소리를 가져갈 때까지. 스피커로 나오는 것은 장치의 지연만큼 더 늦다. */
		double FirstSoundMs = -1.0;
		double ReplyToSoundMs = -1.0;
		/** 소리의 길이. */
		double AudioMs = -1.0;
		/** 다음 토막이 늦어 말이 끊겨 있던 시간의 합. */
		double GapMs = 0.0;
		FString Result;
		FString Text;
	};
	FString MakeSpeechLine(const FSpeechEntry& Entry);
	void AppendSpeech(const FSpeechEntry& Entry);

	FString GetMetricsDir();
}
