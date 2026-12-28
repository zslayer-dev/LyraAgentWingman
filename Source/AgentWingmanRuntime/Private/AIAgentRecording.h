// 녹화 형식과 시나리오 ID 규칙(M1.3).
// 녹화 파일 하나 = 시나리오 하나. 요청·응답 본문은 원문 문자열 그대로 둔다(재생 때 같은 파서로 다시 해석해 같은 결과).
// 헤더는 저장하지 않는다. 키는 HTTP 공급자가 Authorization 헤더에만 넣으므로 본문에 없다.
// ID 규칙: "cmd_" + SHA1(UTF-8 정규화 명령)의 앞 12자리(소문자 16진수). 정규화 = 앞뒤 공백 제거, 연속 공백 하나로, 소문자.
// 월드 컨텍스트는 ID에 넣지 않는다(M2 결정). 대신 컨텍스트 해시(ID·종류 집합)를 함께 저장하고 재생 때 다르면 경고만 한다.

#pragma once

#include "CoreMinimal.h"
#include "AIAgentProviderTypes.h"

namespace AgentWingman::Recording
{
	/** 녹화 파일 형식 버전. */
	inline constexpr int32 FormatVersion = 1;

	/** 녹화 한 건. JSON 키는 필드 이름의 첫 글자 소문자. */
	struct FRecording
	{
		int32 Format = FormatVersion;
		FString ScenarioId;
		FString CommandText;
		FString NormalizedCommand;
		FString RecordedAtUtc;
		FString Profile;
		FString Model;
		FString ReasoningEffort;
		FString WireFormat;
		FString SchemaHash;
		FString PromptHash;
		/** M2.2. 비어 있으면(M1 고정 자료) 재생 때 비교하지 않는다. */
		FString ContextHash;
		FString RequestBody;
		int32 HttpStatus = 0;
		float ElapsedSeconds = 0.f;
		FString ResponseBody;

		/** 녹화 때의 해석 결과. 재생·테스트가 다시 해석한 결과와 비교한다. */
		FString ExpectKind;
		int32 ExpectSteps = 0;
		TArray<FString> ExpectActions;
		FString ExpectReply;
	};

	/** 앞뒤 공백 제거, 연속 공백(줄바꿈 포함)을 공백 하나로, 소문자. */
	FString NormalizeCommand(const FString& CommandText);

	/**
	 * 결정적 시나리오 ID. 잡담은 같은 문장의 명령과 지시가 달라 "chat_"으로 시작한다.
	 * 잡담은 앞에 나눈 말에 따라 답이 달라지므로 그것도 ID에 넣는다. 앞의 말이 없으면 문장만으로 정한다.
	 */
	FString MakeScenarioId(const FString& CommandText, bool bChat = false, const TArray<FAIAgentChatTurn>& ChatHistory = {});

	/** UTF-8 SHA1의 앞 12자리(소문자 16진수). */
	FString HashPrefix12(const FString& Text);

	/** submit_plan 도구 JSON의 해시. 녹화 당시와 지금 스키마가 같은지 본다. 잡담은 도구가 없어 "none". */
	FString GetSchemaHash(bool bChat = false);

	/** 시스템 지시의 해시. */
	FString GetPromptHash(bool bChat = false);

	/** 결과 종류 문자열: Plan / TextOnly / 실패 이유(HttpStatus, ParseFailed 등). */
	FString DescribeResultKind(const FAIAgentProviderResult& Result);

	/** 단계의 action 이름 목록. */
	TArray<FString> GetStepActions(const FAIAgentPlan& Plan);

	/** 응답 본문이 온 결과로 녹화 한 건을 만든다. */
	FRecording MakeRecording(const FString& CommandText, const FString& ProfileName, const FString& WireFormat, const FAIAgentProviderResult& Result,
		const FString& ContextHash = FString(), bool bChat = false, const TArray<FAIAgentChatTurn>& ChatHistory = {});

	FString ToJsonString(const FRecording& Recording);
	bool FromJsonString(const FString& Json, FRecording& OutRecording, FString& OutError);

	/** 재생 때 컨텍스트 해시 경고가 필요한지: 녹화와 현재 해시가 둘 다 있고 다를 때만 true(M1 고정 자료는 해시가 없어 false). */
	bool IsContextHashMismatch(const FRecording& Recording, const FString& CurrentContextHash);

	/** 녹화 JSON에 헤더·키 흔적이 있는지(테스트·저장 전 확인용). */
	bool ContainsSecretMarkers(const FString& Json);

	/** 녹화의 상태·본문을 HTTP 경로와 같은 규칙으로 결과로 바꾼다. 형식 어댑터가 없으면 false. */
	bool BuildResultFromRecording(const FRecording& Recording, int32 RequestId, FAIAgentProviderResult& OutResult, FString& OutError);

	/** 녹화 당시 결과와 다시 해석한 결과가 같은지. 다르면 OutDiff에 이유. */
	bool MatchesExpectation(const FRecording& Recording, const FAIAgentProviderResult& Result, FString& OutDiff);

	/** Saved/AgentWingman/Recordings (절대 경로). */
	FString GetSavedRecordingDir();

	/** 플러그인 Tests/Recordings (절대 경로). 플러그인을 못 찾으면 빈 문자열. */
	FString GetPluginRecordingDir();

	/** AgentWingman.Replay.Set의 값(앞뒤 공백 제거). 비어 있으면 기본 폴더. */
	FString GetReplaySet();

	/** 묶음 이름은 영문·숫자·'-'·'_'만 받는다(빈 이름은 기본 폴더라 통과). */
	bool IsValidReplaySet(const FString& SetName);

	/**
	 * Saved -> 플러그인 순으로 찾는다. AgentWingman.Replay.PluginOnly=1이면 플러그인만 본다.
	 * AgentWingman.Replay.Set이 있으면 각 폴더의 그 하위 폴더만 보고, 없으면 기본 폴더로 넘어가지 않는다.
	 * OutSource는 "Saved" 또는 "Plugin", 묶음을 골랐으면 뒤에 "/이름".
	 */
	bool FindRecordingFile(const FString& ScenarioId, FString& OutPath, FString& OutSource);

	/**
	 * Saved 폴더에 저장(덮어씀). 직렬화는 한 번만 하고, 헤더·키 흔적이 있으면 저장하지 않는다.
	 * @return 실패하면 false와 OutError("SecretMarker" 또는 "WriteFailed").
	 */
	bool SaveRecording(const FRecording& Recording, FString& OutPath, FString& OutError);
}
