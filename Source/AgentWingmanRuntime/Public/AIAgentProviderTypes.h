// 공급자 공통 타입: 형식, 프로필, 요청, 결과(M1.2).
// 프로필은 "OpenAI 호환 엔드포인트" 일반형이라 Ollama·llama.cpp·LM Studio·Gemini 호환을 BaseUrl·모델만 바꿔 쓴다.
// API 키 값은 어디에도 두지 않는다. 프로필에는 환경 변수 "이름"만 둔다.

#pragma once

#include "CoreMinimal.h"
#include "AIAgentPlanTypes.h"
#include "AIAgentProviderTypes.generated.h"

/** 요청·응답 본문 형식. */
UENUM()
enum class EAIAgentWireFormat : uint8
{
	/** /chat/completions. Ollama·Gemini 호환·llama.cpp·LM Studio. */
	ChatCompletions,
	/** /responses. 자리만 둔다(M1 결정 2026-12-10). 고르면 Reason=FormatNotImplemented. */
	Responses,
};

/** 공급자 프로필. 플러그인 Config/DefaultAgentWingman.ini의 +Profiles=(...)로 채운다. */
USTRUCT()
struct FAIAgentProviderProfile
{
	GENERATED_BODY()

	/** 프로필 이름(ActiveProfile과 맞춘다). */
	UPROPERTY(EditAnywhere, Category="Provider")
	FName Name;

	/** 끝에 /chat/completions를 붙일 기본 주소. 예: http://localhost:11434/v1 */
	UPROPERTY(EditAnywhere, Category="Provider")
	FString BaseUrl;

	/** 모델 이름. 비어 있으면 요청하지 않는다(Reason=NoModel). */
	UPROPERTY(EditAnywhere, Category="Provider")
	FString Model;

	/** API 키를 담은 환경 변수의 이름(키 값이 아님). 비어 있으면 Authorization 헤더를 보내지 않는다. */
	UPROPERTY(EditAnywhere, Category="Provider")
	FString ApiKeyEnvVar;

	UPROPERTY(EditAnywhere, Category="Provider")
	EAIAgentWireFormat Format = EAIAgentWireFormat::ChatCompletions;

	/** true면 "tool_choice":"auto"를 보낸다. Ollama 호환 API는 tool_choice 미지원(Ollama openai-compatibility 문서). */
	UPROPERTY(EditAnywhere, Category="Capabilities")
	bool bSupportsToolChoice = false;

	/** true면 "parallel_tool_calls":false를 보낸다(계획은 submit_plan 한 번). */
	UPROPERTY(EditAnywhere, Category="Capabilities")
	bool bSupportsParallelToolCalls = false;

	/** json_schema 응답 형식 지원. M1에서는 기록만 하고 쓰지 않는다. */
	UPROPERTY(EditAnywhere, Category="Capabilities")
	bool bSupportsJsonSchema = false;

	/** 비어 있지 않으면 "reasoning_effort"로 보낸다. */
	UPROPERTY(EditAnywhere, Category="Capabilities")
	FString ReasoningEffort;

	/** 요청 전체 제한 시간(초). 0이면 UAIAgentSettings::RequestTimeoutSeconds. */
	UPROPERTY(EditAnywhere, Category="Timeout", meta=(ClampMin="0.0"))
	float TimeoutSeconds = 0.f;

	/** 활동 제한 시간(초). 0이면 엔진 기본값(BaseEngine.ini, 30초). 걸리면 엔진은 ConnectionError로 분류한다(HttpRequestCommon.cpp:303~305). */
	UPROPERTY(EditAnywhere, Category="Timeout", meta=(ClampMin="0.0"))
	float ActivityTimeoutSeconds = 0.f;
};

/** 잡담 한 번: 플레이어의 말과 동료의 대답. */
struct FAIAgentChatTurn
{
	FString PlayerText;
	FString Reply;
};

/** 공급자에 넘기는 요청 하나. */
struct FAIAgentProviderRequest
{
	/** 플레이어 자연어 명령. */
	FString CommandText;

	/** 잡담(M3.14). 행동 도구 없이 잡담용 지시로 묻는다. 답은 말로만 쓰고 계획으로 실행하지 않는다. */
	bool bChat = false;

	/** 이 잡담 전에 나눈 말(오래된 것부터). 명령에는 넣지 않는다. */
	TArray<FAIAgentChatTurn> ChatHistory;

	/** 월드 컨텍스트 문자열(M2.2: 짧은 JSON, AgentWingman::WorldContext::BuildContextJson). 비어 있으면 고정 문자열. */
	FString WorldContext;

	/** 컨텍스트 해시(ID·종류 집합, 거리 제외). 녹화에 저장하고 재생 때 비교한다(M2 결정). 비어 있으면 비교하지 않는다. */
	FString ContextHash;

	/** 명령 접수 시각(FPlatformTime::Seconds, M2.3). 요청·이동 측정이 같은 기준을 쓴다. 0이면 공급자에 보낸 시각을 쓴다. */
	double ReceivedSeconds = 0.0;

	/** 명령 접수부터 첫 반응(화면 텍스트 등록)까지(ms, M2.3). 음수면 모름. */
	double AckMs = -1.0;
};

/** 실패 분류. 로그의 Reason= 값이 이 이름이다. */
enum class EAIAgentRequestFailure : uint8
{
	None,
	/** 연결 실패·활동 타임아웃(GetFailureReason() == ConnectionError). */
	ConnectionError,
	/** 전체 제한 시간 초과(GetFailureReason() == TimedOut). */
	TimedOut,
	Cancelled,
	/** 응답은 왔으나 상태 코드가 2xx가 아님(4xx·5xx는 성공 플래그로 온다). */
	HttpStatus,
	/** 2xx였으나 파서가 실패. */
	ParseFailed,
	MissingApiKey,
	/** 원격 호스트인데 AgentWingman.AllowCloud=0. */
	CloudBlocked,
	NoModel,
	ProfileNotFound,
	FormatNotImplemented,
	/** 재생(Mock) 공급자에 이 명령의 녹화가 없음(M1.3). Detail은 시나리오 ID. */
	NoRecording,
	/** 요청 본문을 만들지 못함. */
	BuildFailed,
	Other,
};

AGENTWINGMANRUNTIME_API const TCHAR* LexToString(EAIAgentRequestFailure Failure);

/** 공급자 결과. 키·헤더는 담지 않는다. */
struct FAIAgentProviderResult
{
	int32 RequestId = 0;

	EAIAgentRequestFailure Failure = EAIAgentRequestFailure::None;

	/** 실패에 붙는 짧은 설명(예: 파서 이유 코드, 환경 변수 이름). 키 값은 넣지 않는다. */
	FString FailureDetail;

	/** HTTP 상태 코드. 응답이 없으면 0. */
	int32 HttpStatus = 0;

	/** Failure == None일 때 유효(Plan 또는 TextOnly). ParseFailed면 파서 결과 그대로. */
	FAIAgentParseResult ParseResult;

	/** 응답 본문 원문(M1.3 녹화용). */
	FString ResponseBody;

	/** 보낸 요청 본문(M1.3 녹화용). 키는 헤더에만 있어 본문에는 없다. 재생 결과는 비어 있다. */
	FString RequestBody;

	/** 실제로 쓴 모델(시험용 덮어쓰기 반영)과 reasoning 설정. 녹화·측정 로그용. 재생은 녹화 값을 담는다. */
	FString Model;
	FString ReasoningEffort;

	/** 누가 답했는지(M3.6 출처 표시). 로그의 Provider= 값과 같다: 프로필 이름, Mock, Rule, Debug. 서브시스템이 채운다. */
	FString Provider;

	/** 재생 결과일 때만: 녹화 당시의 프로필 이름. */
	FString RecordedProfile;

	/** HTTP 경과 시간(IHttpRequest::GetElapsedTime). */
	float ElapsedSeconds = 0.f;

	bool IsSuccess() const { return Failure == EAIAgentRequestFailure::None; }
};
