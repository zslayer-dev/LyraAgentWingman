#include "AIAgentHttpProvider.h"

#include "AIAgentSettings.h"
#include "AIAgentWireFormat.h"
#include "AgentWingmanLog.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HttpModule.h"
#include "Interfaces/IHttpResponse.h"
#include "PlatformHttp.h"

// 원격(유료) 공급자 차단. M1은 로컬만 호출한다.
static TAutoConsoleVariable<bool> CVarAgentWingmanAllowCloud(
	TEXT("AgentWingman.AllowCloud"),
	false,
	TEXT("1이면 localhost가 아닌 BaseUrl로도 요청을 보낸다. 0이면 Reason=CloudBlocked."));

// 시험용: 0보다 크면 프로필 TimeoutSeconds 대신 이 값(초).
static TAutoConsoleVariable<float> CVarAgentWingmanDebugTimeoutOverride(
	TEXT("AgentWingman.Debug.TimeoutOverride"),
	0.f,
	TEXT("0보다 크면 요청 전체 제한 시간(초)을 이 값으로 덮어쓴다. 시험용."));

// 시험용: 비어 있지 않으면 프로필 Model 대신 이 값.
static TAutoConsoleVariable<FString> CVarAgentWingmanDebugModelOverride(
	TEXT("AgentWingman.Debug.ModelOverride"),
	TEXT(""),
	TEXT("비어 있지 않으면 프로필 모델 이름을 이 값으로 덮어쓴다. 시험용."));

const TCHAR* LexToString(EAIAgentRequestFailure Failure)
{
	switch (Failure)
	{
	case EAIAgentRequestFailure::None: return TEXT("None");
	case EAIAgentRequestFailure::ConnectionError: return TEXT("ConnectionError");
	case EAIAgentRequestFailure::TimedOut: return TEXT("TimedOut");
	case EAIAgentRequestFailure::Cancelled: return TEXT("Cancelled");
	case EAIAgentRequestFailure::HttpStatus: return TEXT("HttpStatus");
	case EAIAgentRequestFailure::ParseFailed: return TEXT("ParseFailed");
	case EAIAgentRequestFailure::MissingApiKey: return TEXT("MissingApiKey");
	case EAIAgentRequestFailure::CloudBlocked: return TEXT("CloudBlocked");
	case EAIAgentRequestFailure::NoModel: return TEXT("NoModel");
	case EAIAgentRequestFailure::ProfileNotFound: return TEXT("ProfileNotFound");
	case EAIAgentRequestFailure::FormatNotImplemented: return TEXT("FormatNotImplemented");
	case EAIAgentRequestFailure::NoRecording: return TEXT("NoRecording");
	case EAIAgentRequestFailure::BuildFailed: return TEXT("BuildFailed");
	case EAIAgentRequestFailure::Other:
	default: return TEXT("Other");
	}
}

namespace AgentWingman::HttpProviderPrivate
{
	/** 엔진 실패 이유 -> 우리 분류(IHttpBase.h:58~71). */
	EAIAgentRequestFailure ClassifyFailureReason(EHttpFailureReason Reason)
	{
		switch (Reason)
		{
		case EHttpFailureReason::ConnectionError: return EAIAgentRequestFailure::ConnectionError;
		case EHttpFailureReason::TimedOut: return EAIAgentRequestFailure::TimedOut;
		case EHttpFailureReason::Cancelled: return EAIAgentRequestFailure::Cancelled;
		default: return EAIAgentRequestFailure::Other;
		}
	}
}

FAIAgentHttpProvider::FAIAgentHttpProvider(const FAIAgentProviderProfile& InProfile, const TSharedRef<IAIAgentWireFormat>& InFormat)
	: Profile(InProfile)
	, Format(InFormat)
{
}

FAIAgentHttpProvider::~FAIAgentHttpProvider()
{
	CancelAll();
}

FString FAIAgentHttpProvider::Describe() const
{
	return FString::Printf(TEXT("Profile=%s Model=%s"), *Profile.Name.ToString(), *Profile.Model);
}

bool FAIAgentHttpProvider::IsLocalHostUrl(const FString& Url)
{
	// FPlatformHttp::GetUrlDomain은 첫 ':'에서 자르므로 "[::1]:11434"를 "["로 돌려준다(GenericPlatformHttp.cpp:505~512).
	// 그래서 호스트 부분을 직접 자른다: "://" 뒤 ~ 첫 '/'·'?'·'#' 앞, 대괄호 IPv6면 ']'까지, 아니면 ":포트" 앞까지.
	// 사용자 정보(@)나 역슬래시가 있으면 호스트를 다르게 읽을 수 있다(http://127.0.0.1:80@다른곳/). 쓸 일이 없으므로 원격으로 본다.
	if (Url.Contains(TEXT("@")) || Url.Contains(TEXT("\\")))
	{
		return false;
	}
	FString HostAndPort = Url;
	const int32 SchemeEnd = HostAndPort.Find(TEXT("://"));
	if (SchemeEnd != INDEX_NONE)
	{
		HostAndPort.RightChopInline(SchemeEnd + 3);
	}
	int32 PathStart = INDEX_NONE;
	if (HostAndPort.FindChar(TEXT('/'), PathStart)) { HostAndPort.LeftInline(PathStart); }
	if (HostAndPort.FindChar(TEXT('?'), PathStart)) { HostAndPort.LeftInline(PathStart); }
	if (HostAndPort.FindChar(TEXT('#'), PathStart)) { HostAndPort.LeftInline(PathStart); }

	FString Host = HostAndPort;
	if (Host.StartsWith(TEXT("[")))
	{
		int32 BracketEnd = INDEX_NONE;
		if (Host.FindChar(TEXT(']'), BracketEnd))
		{
			Host.LeftInline(BracketEnd + 1);
		}
	}
	else
	{
		int32 PortStart = INDEX_NONE;
		if (Host.FindChar(TEXT(':'), PortStart))
		{
			Host.LeftInline(PortStart);
		}
	}

	return Host.Equals(TEXT("localhost"), ESearchCase::IgnoreCase)
		|| Host == TEXT("127.0.0.1")
		|| Host == TEXT("[::1]");
}

bool FAIAgentHttpProvider::StartRequest(int32 RequestId, const FAIAgentProviderRequest& Request,
	FAIAgentProviderCompleteDelegate OnComplete, FAIAgentProviderResult& OutImmediateFailure)
{
	check(IsInGameThread());

	OutImmediateFailure = FAIAgentProviderResult();
	OutImmediateFailure.RequestId = RequestId;

	// 요청마다 시험용 덮어쓰기를 반영한 프로필 사본.
	FAIAgentProviderProfile EffectiveProfile = Profile;
	const FString ModelOverride = CVarAgentWingmanDebugModelOverride.GetValueOnGameThread();
	if (!ModelOverride.IsEmpty())
	{
		EffectiveProfile.Model = ModelOverride;
	}

	if (EffectiveProfile.Model.IsEmpty())
	{
		OutImmediateFailure.Failure = EAIAgentRequestFailure::NoModel;
		return false;
	}

	if (!IsLocalHostUrl(EffectiveProfile.BaseUrl) && !CVarAgentWingmanAllowCloud.GetValueOnGameThread())
	{
		OutImmediateFailure.Failure = EAIAgentRequestFailure::CloudBlocked;
		OutImmediateFailure.FailureDetail = FPlatformHttp::GetUrlDomain(EffectiveProfile.BaseUrl);
		return false;
	}

	// API 키: 환경 변수 이름으로만 읽고 Authorization 헤더에만 쓴다. 값은 로그·결과에 넣지 않는다.
	FString AuthorizationValue;
	if (!EffectiveProfile.ApiKeyEnvVar.IsEmpty())
	{
		const FString ApiKey = FPlatformMisc::GetEnvironmentVariable(*EffectiveProfile.ApiKeyEnvVar);
		if (ApiKey.IsEmpty())
		{
			OutImmediateFailure.Failure = EAIAgentRequestFailure::MissingApiKey;
			OutImmediateFailure.FailureDetail = EffectiveProfile.ApiKeyEnvVar;
			return false;
		}
		AuthorizationValue = TEXT("Bearer ") + ApiKey;
	}

	FString Body;
	FString BuildError;
	if (!Format->BuildRequestBody(EffectiveProfile, Request, Body, BuildError))
	{
		OutImmediateFailure.Failure = EAIAgentRequestFailure::BuildFailed;
		OutImmediateFailure.FailureDetail = BuildError;
		return false;
	}

	FString Url = EffectiveProfile.BaseUrl;
	Url.RemoveFromEnd(TEXT("/"));
	Url += Format->GetEndpointPath();

	// 제한 시간: 시험용 덮어쓰기 > 프로필 > 설정 기본값(RequestTimeoutSeconds).
	const float DebugTimeout = CVarAgentWingmanDebugTimeoutOverride.GetValueOnGameThread();
	const float TimeoutSeconds = DebugTimeout > 0.f ? DebugTimeout
		: (EffectiveProfile.TimeoutSeconds > 0.f ? EffectiveProfile.TimeoutSeconds : GetDefault<UAIAgentSettings>()->RequestTimeoutSeconds);

	const FHttpRequestRef HttpRequest = FHttpModule::Get().CreateRequest();
	HttpRequest->SetURL(Url);
	HttpRequest->SetVerb(TEXT("POST"));
	HttpRequest->SetHeader(TEXT("Content-Type"), TEXT("application/json"));
	if (!AuthorizationValue.IsEmpty())
	{
		HttpRequest->SetHeader(TEXT("Authorization"), AuthorizationValue);
	}
	HttpRequest->SetContentAsString(Body);
	HttpRequest->SetTimeout(TimeoutSeconds);
	if (EffectiveProfile.ActivityTimeoutSeconds > 0.f)
	{
		HttpRequest->SetActivityTimeout(EffectiveProfile.ActivityTimeoutSeconds);
	}

	const TWeakPtr<FAIAgentHttpProvider> WeakThis = SharedThis(this);
	HttpRequest->OnProcessRequestComplete().BindLambda(
		[WeakThis, RequestId](FHttpRequestPtr CompletedRequest, FHttpResponsePtr Response, bool bProcessedSuccessfully)
		{
			// UObject·공급자 상태를 건드리기 전에 스레드부터 본다.
			if (!IsInGameThread())
			{
				UE_LOG(LogAgentWingman, Warning, TEXT("Request %d discarded: off game thread"), RequestId);
				return;
			}

			const TSharedPtr<FAIAgentHttpProvider> PinnedThis = WeakThis.Pin();
			if (!PinnedThis.IsValid())
			{
				UE_LOG(LogAgentWingman, Log, TEXT("Request %d discarded: late response"), RequestId);
				return;
			}

			PinnedThis->HandleRequestComplete(RequestId, CompletedRequest, Response, bProcessedSuccessfully);
		});

	UE_LOG(LogAgentWingman, Log, TEXT("Request %d started: Profile=%s Model=%s Format=%s Timeout=%.1f Bytes=%d"),
		RequestId, *EffectiveProfile.Name.ToString(), *EffectiveProfile.Model,
		*StaticEnum<EAIAgentWireFormat>()->GetNameStringByValue(static_cast<int64>(EffectiveProfile.Format)),
		TimeoutSeconds, Body.Len());

	InFlight.Add(RequestId, FInFlightRequest{ HttpRequest, MoveTemp(OnComplete), Body, EffectiveProfile.Model, EffectiveProfile.ReasoningEffort });

	if (!HttpRequest->ProcessRequest())
	{
		// 사전 점검(PreCheck·SetupRequest) 실패면 엔진이 게임 스레드에서 완료 델리게이트를 그 자리에서 부른 뒤 false를 돌려준다
		// (HttpRequestCommon.cpp:182~199, 222~228). 그 콜백이 이미 결과를 넘겼으면(InFlight에서 빠짐) 시작된 것으로 보고
		// 여기서 다시 실패를 넘기지 않는다(결과 한 번만, IAIAgentProvider 계약).
		if (!InFlight.Contains(RequestId))
		{
			return true;
		}

		// 콜백이 아직 안 왔다: 델리게이트를 끊어 나중에 겹치지 않게 하고 즉시 실패로 돌려준다.
		HttpRequest->OnProcessRequestComplete().Unbind();
		InFlight.Remove(RequestId);
		OutImmediateFailure.Failure = EAIAgentRequestFailure::Other;
		OutImmediateFailure.FailureDetail = TEXT("ProcessRequestFailed");
		return false;
	}

	return true;
}

void FAIAgentHttpProvider::CancelAll()
{
	// 목록을 먼저 떼어 낸다(취소 중 재진입 대비).
	TMap<int32, FInFlightRequest> ToCancel = MoveTemp(InFlight);
	InFlight.Reset();

	for (TPair<int32, FInFlightRequest>& Pair : ToCancel)
	{
		if (Pair.Value.HttpRequest.IsValid())
		{
			Pair.Value.HttpRequest->OnProcessRequestComplete().Unbind();
			Pair.Value.HttpRequest->CancelRequest();
		}
	}
}

void FAIAgentHttpProvider::HandleRequestComplete(int32 RequestId, FHttpRequestPtr HttpRequest, FHttpResponsePtr HttpResponse, bool bProcessedSuccessfully)
{
	FInFlightRequest Entry;
	if (!InFlight.RemoveAndCopyValue(RequestId, Entry))
	{
		UE_LOG(LogAgentWingman, Log, TEXT("Request %d discarded: late response"), RequestId);
		return;
	}

	FAIAgentProviderResult Result;
	Result.RequestId = RequestId;
	Result.ElapsedSeconds = HttpRequest.IsValid() ? HttpRequest->GetElapsedTime() : 0.f;
	Result.RequestBody = MoveTemp(Entry.RequestBody);
	Result.Model = Entry.Model;
	Result.ReasoningEffort = Entry.ReasoningEffort;

	if (!bProcessedSuccessfully || !HttpResponse.IsValid())
	{
		// 연결 실패·타임아웃·취소. 이유는 요청의 GetFailureReason()으로(IHttpBase.h:121).
		const EHttpFailureReason EngineReason = HttpRequest.IsValid() ? HttpRequest->GetFailureReason() : EHttpFailureReason::Other;
		Result.Failure = AgentWingman::HttpProviderPrivate::ClassifyFailureReason(EngineReason);
		Result.FailureDetail = LexToString(EngineReason);
		Result.HttpStatus = HttpResponse.IsValid() ? HttpResponse->GetResponseCode() : 0;
	}
	else
	{
		Result.HttpStatus = HttpResponse->GetResponseCode();
		Result.ResponseBody = HttpResponse->GetContentAsString();

		if (!EHttpResponseCodes::IsOk(Result.HttpStatus))
		{
			// 4xx·5xx는 성공 플래그로 오므로 상태 코드로 분류한다.
			Result.Failure = EAIAgentRequestFailure::HttpStatus;
		}
		else
		{
			Result.ParseResult = Format->ParseResponseBody(Result.ResponseBody);
			if (Result.ParseResult.IsFailed())
			{
				Result.Failure = EAIAgentRequestFailure::ParseFailed;
				Result.FailureDetail = Result.ParseResult.FailReason;
			}
		}
	}

	Entry.OnComplete.ExecuteIfBound(Result);
}
