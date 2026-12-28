#include "AIAgentSubsystem.h"
#include "AIAgentHttpProvider.h"
#include "AIAgentMetrics.h"
#include "AIAgentPlanParser.h"
#include "AIAgentProvider.h"
#include "AIAgentRecording.h"
#include "AIAgentRecordingProvider.h"
#include "AIAgentReplayProvider.h"
#include "AIAgentSettings.h"
#include "AIAgentWireFormat.h"
#include "AgentWingmanLog.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(AIAgentSubsystem)

// 공급자 전환(M1.3). ECVF_Default라 패키징 빌드에서도 ini·명령줄로 바꿀 수 있다.
static TAutoConsoleVariable<FString> CVarAgentWingmanProvider(
	TEXT("AgentWingman.Provider"),
	TEXT(""),
	TEXT("공급자 선택. 비우면 설정 ActiveProfile, Mock이면 녹화 재생, 그 밖에는 프로필 이름(Local, Gemini, Claude, OpenAI, vLLM). 진행 중 요청이 없을 때 다음 명령부터 적용."));

static TAutoConsoleVariable<bool> CVarAgentWingmanRecord(
	TEXT("AgentWingman.Record"),
	false,
	TEXT("1이면 HTTP 공급자 응답을 Saved/AgentWingman/Recordings/<시나리오 ID>.json에 녹화한다(헤더 미저장). Mock이면 무시."));

namespace AgentWingman::SubsystemPrivate
{
	/** AgentWingman.Provider의 재생 공급자 이름이자 로그 Provider= 값. */
	const TCHAR* const MockProviderName = AgentWingman::Metrics::MockProviderName;

	/** 로그용: 줄바꿈을 없애고 길이를 자른다. */
	FString OneLine(const FString& Text, int32 MaxLength)
	{
		FString Out = Text.Left(MaxLength);
		Out.ReplaceInline(TEXT("\r"), TEXT(" "));
		Out.ReplaceInline(TEXT("\n"), TEXT(" "));
		if (Text.Len() > MaxLength)
		{
			Out += TEXT("...");
		}
		return Out;
	}

	FString DescribeSteps(const FAIAgentPlan& Plan)
	{
		TArray<FString> Parts;
		for (const FAIAgentPlanStep& Step : Plan.Steps)
		{
			TArray<FString> Args;
			if (!Step.TargetId.IsEmpty())
			{
				Args.Add(FString::Printf(TEXT("targetId=%s"), *Step.TargetId));
			}
			if (!Step.AbilityId.IsEmpty())
			{
				Args.Add(FString::Printf(TEXT("abilityId=%s"), *Step.AbilityId));
			}
			if (Step.DurationSeconds > 0.f)
			{
				Args.Add(FString::Printf(TEXT("durationSeconds=%.1f"), Step.DurationSeconds));
			}
			Parts.Add(FString::Printf(TEXT("%s(%s)"), *Step.Action, *FString::Join(Args, TEXT(","))));
		}
		return FString::Printf(TEXT("[%s]"), *FString::Join(Parts, TEXT(", ")));
	}
}

void UAIAgentSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);

	const UAIAgentSettings* Settings = GetDefault<UAIAgentSettings>();
	UE_LOG(LogAgentWingman, Log, TEXT("AIAgentSubsystem Initialize (RequestTimeoutSeconds=%.1f ActiveProfile=%s Profiles=%d)"),
		Settings->RequestTimeoutSeconds, *Settings->ActiveProfile.ToString(), Settings->Profiles.Num());
}

void UAIAgentSubsystem::Deinitialize()
{
	// PIE 종료 때 남은 요청을 잊고 공급자를 취소한다. 공급자는 완료 델리게이트를 끊고 취소하므로 늦은 콜백이 오지 않는다.
	// 보통은 GameState 컴포넌트 EndPlay가 먼저 자기 요청을 CancelRequest하고 "Request %d cancelled"를 찍어서 여기엔 남지 않는다.
	for (const TPair<int32, FInFlightRequest>& Pair : InFlightRequests)
	{
		UE_LOG(LogAgentWingman, Log, TEXT("Request %d dropped: subsystem deinitialize"), Pair.Key);
	}
	InFlightRequests.Reset();

	if (Provider.IsValid())
	{
		Provider->CancelAll();
		Provider.Reset();
	}
	ProviderKey.Reset();
	ProviderLabel.Reset();

	UE_LOG(LogAgentWingman, Log, TEXT("AIAgentSubsystem Deinitialize"));
	Super::Deinitialize();
}

FString UAIAgentSubsystem::GetWantedProviderName() const
{
	const FString Override = CVarAgentWingmanProvider.GetValueOnGameThread().TrimStartAndEnd();
	return Override.IsEmpty() ? GetDefault<UAIAgentSettings>()->ActiveProfile.ToString() : Override;
}

IAIAgentProvider* UAIAgentSubsystem::GetOrCreateProvider(FAIAgentProviderResult& OutFailure)
{
	const FString WantedName = GetWantedProviderName();
	const bool bMock = WantedName.Equals(AgentWingman::SubsystemPrivate::MockProviderName, ESearchCase::IgnoreCase);
	const bool bRecord = CVarAgentWingmanRecord.GetValueOnGameThread();
	const FString WantedKey = FString::Printf(TEXT("%s|Record=%d"), *WantedName, (bRecord && !bMock) ? 1 : 0);

	if (Provider.IsValid() && (ProviderKey == WantedKey || InFlightRequests.Num() > 0))
	{
		// 진행 중 요청이 있으면 선택이 바뀌어도 기존 공급자를 유지한다(진행 중 응답을 잃지 않게).
		return Provider.Get();
	}

	if (Provider.IsValid())
	{
		Provider->CancelAll();
	}
	Provider.Reset();
	ProviderKey.Reset();
	ProviderLabel = WantedName;
	ProviderModel.Reset();
	ProviderReasoningEffort.Reset();

	if (bMock)
	{
		if (bRecord)
		{
			UE_LOG(LogAgentWingman, Warning, TEXT("AgentWingman.Record ignored: Provider=Mock"));
		}
		Provider = MakeShared<FAIAgentReplayProvider>();
		ProviderKey = WantedKey;
		ProviderLabel = AgentWingman::SubsystemPrivate::MockProviderName;
		UE_LOG(LogAgentWingman, Log, TEXT("Provider selected: %s"), *Provider->Describe());
		return Provider.Get();
	}

	const UAIAgentSettings* Settings = GetDefault<UAIAgentSettings>();
	const FAIAgentProviderProfile* Profile = Settings->FindProfile(FName(*WantedName));
	if (!Profile)
	{
		OutFailure.Failure = EAIAgentRequestFailure::ProfileNotFound;
		OutFailure.FailureDetail = WantedName;
		return nullptr;
	}

	const TSharedPtr<IAIAgentWireFormat> Format = IAIAgentWireFormat::Create(Profile->Format);
	const FString FormatName = StaticEnum<EAIAgentWireFormat>()->GetNameStringByValue(static_cast<int64>(Profile->Format));
	if (!Format.IsValid())
	{
		OutFailure.Failure = EAIAgentRequestFailure::FormatNotImplemented;
		OutFailure.FailureDetail = FormatName;
		return nullptr;
	}

	const TSharedRef<FAIAgentHttpProvider> HttpProvider = MakeShared<FAIAgentHttpProvider>(*Profile, Format.ToSharedRef());
	if (bRecord)
	{
		// M1.2 HTTP 공급자를 그대로 두고 바깥에서 감싼다.
		Provider = MakeShared<FAIAgentRecordingProvider>(HttpProvider, Profile->Name.ToString(), FormatName);
	}
	else
	{
		Provider = HttpProvider;
	}
	ProviderKey = WantedKey;
	ProviderLabel = Profile->Name.ToString();
	ProviderModel = Profile->Model;
	ProviderReasoningEffort = Profile->ReasoningEffort;
	UE_LOG(LogAgentWingman, Log, TEXT("Provider selected: %s"), *Provider->Describe());
	return Provider.Get();
}

UAIAgentSubsystem::FInFlightRequest UAIAgentSubsystem::MakeInFlight(const FAIAgentProviderRequest& Request)
{
	FInFlightRequest InFlight;
	InFlight.CommandText = Request.CommandText;
	InFlight.StartTimeSeconds = Request.ReceivedSeconds > 0.0 ? Request.ReceivedSeconds : FPlatformTime::Seconds();
	InFlight.AckMs = Request.AckMs;
	InFlight.ScenarioId = AgentWingman::Recording::MakeScenarioId(Request.CommandText, Request.bChat, Request.ChatHistory);
	return InFlight;
}

FAIAgentProviderResult UAIAgentSubsystem::CompleteRuleRequest(int32 RequestId, const FAIAgentProviderRequest& Request, const FAIAgentPlan& Plan)
{
	FAIAgentParseResult ParseResult;
	FString Reason;
	if (AgentWingman::PlanParser::ValidatePlan(Plan, Reason))
	{
		ParseResult.Outcome = EAIAgentParseOutcome::Plan;
		ParseResult.Plan = Plan;
	}
	else
	{
		// 규칙 표가 잘못된 경우(코드 오류). LLM 계획과 같은 이유 코드로 남긴다.
		ParseResult.FailReason = Reason;
	}
	return CompleteLocalRequest(RequestId, Request, ParseResult, AgentWingman::Metrics::RuleProviderName);
}

FAIAgentProviderResult UAIAgentSubsystem::CompleteLocalRequest(int32 RequestId, const FAIAgentProviderRequest& Request,
	const FAIAgentParseResult& ParseResult, const FString& Label)
{
	check(IsInGameThread());

	FAIAgentProviderResult Result;
	Result.RequestId = RequestId;
	Result.ParseResult = ParseResult;
	if (ParseResult.IsFailed())
	{
		Result.Failure = EAIAgentRequestFailure::ParseFailed;
		Result.FailureDetail = ParseResult.FailReason;
	}

	FInFlightRequest InFlight = MakeInFlight(Request);
	InFlight.ProviderLabel = Label;
	Result.Provider = Label;
	LogResult(Result, InFlight.ProviderLabel);
	WriteMetrics(Result, InFlight);
	return Result;
}

bool UAIAgentSubsystem::StartRequest(int32 RequestId, const FAIAgentProviderRequest& Request, FAIAgentProviderCompleteDelegate OnComplete,
	FAIAgentProviderResult& OutFailure)
{
	check(IsInGameThread());

	OutFailure = FAIAgentProviderResult();
	OutFailure.RequestId = RequestId;
	FAIAgentProviderResult& Failure = OutFailure;

	FInFlightRequest Pending = MakeInFlight(Request);

	if (InFlightRequests.Contains(RequestId))
	{
		// ID는 AllocateRequestId가 한 번씩만 내주므로 겹치면 호출 쪽 버그다.
		Failure.Failure = EAIAgentRequestFailure::Other;
		Failure.FailureDetail = TEXT("DuplicateRequestId");
		Pending.ProviderLabel = GetWantedProviderName();
		Failure.Provider = Pending.ProviderLabel;
		LogResult(Failure, Pending.ProviderLabel);
		return false;
	}

	IAIAgentProvider* ActiveProvider = GetOrCreateProvider(Failure);
	Pending.ProviderLabel = ActiveProvider ? ProviderLabel : GetWantedProviderName();
	if (!ActiveProvider)
	{
		Failure.Provider = Pending.ProviderLabel;
		LogResult(Failure, Pending.ProviderLabel);
		WriteMetrics(Failure, Pending);
		return false;
	}

	// cold 추정(측정 로그용): 같은 모델의 첫 요청이거나 마지막 완료 뒤 오래 지났다. Mock은 항상 false.
	if (!ProviderModel.IsEmpty())
	{
		const double* LastComplete = LastCompleteSecondsByModel.Find(ProviderModel);
		Pending.bColdGuess = !LastComplete || (Pending.StartTimeSeconds - *LastComplete) > AgentWingman::Metrics::ColdGapSeconds;
	}

	// 결과가 오기 전에 목록에 넣는다(공급자가 이 호출 안에서 완료를 부를 수 있다).
	// 약참조(UObject) 델리게이트라 서브시스템이 사라진 뒤에는 부르지 않는다.
	Pending.OnComplete = MoveTemp(OnComplete);
	InFlightRequests.Add(RequestId, MoveTemp(Pending));

	const bool bStarted = ActiveProvider->StartRequest(RequestId, Request,
		FAIAgentProviderCompleteDelegate::CreateUObject(this, &UAIAgentSubsystem::HandleProviderComplete), Failure);

	if (!bStarted)
	{
		FInFlightRequest Removed;
		InFlightRequests.RemoveAndCopyValue(RequestId, Removed);
		// 공급자가 결과를 새로 초기화하므로 호출 뒤에 채운다.
		Failure.Provider = Removed.ProviderLabel;
		LogResult(Failure, Removed.ProviderLabel);
		WriteMetrics(Failure, Removed);
	}

	return bStarted;
}

FString UAIAgentSubsystem::GetInFlightProvider(int32 RequestId) const
{
	const FInFlightRequest* Request = InFlightRequests.Find(RequestId);
	return Request ? Request->ProviderLabel : FString();
}

void UAIAgentSubsystem::CancelRequest(int32 RequestId)
{
	InFlightRequests.Remove(RequestId);
}

void UAIAgentSubsystem::HandleProviderComplete(const FAIAgentProviderResult& Result)
{
	if (!IsInGameThread())
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("Request %d discarded: off game thread"), Result.RequestId);
		return;
	}

	// 목록에 없는 ID(취소됨·무효화됨)는 늦은 응답으로 버린다.
	FInFlightRequest Pending;
	if (!InFlightRequests.RemoveAndCopyValue(Result.RequestId, Pending))
	{
		UE_LOG(LogAgentWingman, Log, TEXT("Request %d discarded: late response"), Result.RequestId);
		return;
	}

	// 응답이 왔으면(모델이 올라와 있음) cold 추정 기준 시각을 갱신한다. Mock은 모델 키가 없어 건너뛴다.
	if (!ProviderModel.IsEmpty() && Result.HttpStatus > 0 && Pending.ProviderLabel != AgentWingman::SubsystemPrivate::MockProviderName)
	{
		LastCompleteSecondsByModel.Add(ProviderModel, FPlatformTime::Seconds());
	}

	LogResult(Result, Pending.ProviderLabel);
	WriteMetrics(Result, Pending);

	// 요청 상태를 든 쪽(GameState 컴포넌트)에 돌려준다. 약참조라 컴포넌트가 사라졌으면 부르지 않는다.
	FAIAgentProviderResult Labelled = Result;
	Labelled.Provider = Pending.ProviderLabel;
	Pending.OnComplete.ExecuteIfBound(Labelled);
}

void UAIAgentSubsystem::WriteMetrics(const FAIAgentProviderResult& Result, const FInFlightRequest& Request)
{
	AgentWingman::Metrics::FEntry Entry;
	Entry.RequestId = Result.RequestId;
	AgentWingman::Metrics::SetProvider(Entry, Request.ProviderLabel, ProviderModel, ProviderReasoningEffort);
	Entry.ScenarioId = Request.ScenarioId;
	Entry.CommandText = Request.CommandText;
	Entry.bColdGuess = Request.bColdGuess;
	Entry.WallSeconds = FPlatformTime::Seconds() - Request.StartTimeSeconds;
	Entry.AckMs = Request.AckMs;
	AgentWingman::Metrics::Append(Entry, Result);
}

void UAIAgentSubsystem::LogResult(const FAIAgentProviderResult& Result, const FString& ProviderLabel)
{
	using namespace AgentWingman::SubsystemPrivate;

	const int32 Id = Result.RequestId;
	const TCHAR* const P = *ProviderLabel;

	switch (Result.Failure)
	{
	case EAIAgentRequestFailure::None:
		if (Result.ParseResult.IsPlan())
		{
			UE_LOG(LogAgentWingman, Log, TEXT("Request %d done: Provider=%s Result=Plan Steps=%d Status=%d Elapsed=%.2f"),
				Id, P, Result.ParseResult.Plan.Steps.Num(), Result.HttpStatus, Result.ElapsedSeconds);
			UE_LOG(LogAgentWingman, Log, TEXT("Request %d plan: Reply=\"%s\" Steps=%s"),
				Id, *OneLine(Result.ParseResult.Plan.Reply, 200), *DescribeSteps(Result.ParseResult.Plan));
		}
		else
		{
			UE_LOG(LogAgentWingman, Log, TEXT("Request %d done: Provider=%s Result=TextOnly Status=%d Elapsed=%.2f Text=\"%s\""),
				Id, P, Result.HttpStatus, Result.ElapsedSeconds, *OneLine(Result.ParseResult.Text, 300));
		}
		break;

	case EAIAgentRequestFailure::HttpStatus:
		// 본문은 서버 오류 메시지(키는 요청 헤더에만 있고 본문에 없다). 앞부분만.
		UE_LOG(LogAgentWingman, Warning, TEXT("Request %d failed: Provider=%s Reason=HttpStatus Status=%d Elapsed=%.2f Body=\"%s\""),
			Id, P, Result.HttpStatus, Result.ElapsedSeconds, *OneLine(Result.ResponseBody, 300));
		break;

	case EAIAgentRequestFailure::ParseFailed:
		UE_LOG(LogAgentWingman, Warning, TEXT("Request %d failed: Provider=%s Reason=ParseFailed:%s Status=%d Elapsed=%.2f"),
			Id, P, *Result.FailureDetail, Result.HttpStatus, Result.ElapsedSeconds);
		break;

	case EAIAgentRequestFailure::MissingApiKey:
		// 환경 변수 이름만 찍는다. 값은 찍지 않는다.
		UE_LOG(LogAgentWingman, Warning, TEXT("Request %d failed: Provider=%s Reason=MissingApiKey Env=%s"), Id, P, *Result.FailureDetail);
		break;

	case EAIAgentRequestFailure::ConnectionError:
	case EAIAgentRequestFailure::TimedOut:
	case EAIAgentRequestFailure::Cancelled:
		UE_LOG(LogAgentWingman, Warning, TEXT("Request %d failed: Provider=%s Reason=%s Elapsed=%.2f"),
			Id, P, LexToString(Result.Failure), Result.ElapsedSeconds);
		break;

	default:
		UE_LOG(LogAgentWingman, Warning, TEXT("Request %d failed: Provider=%s Reason=%s%s%s"),
			Id, P, LexToString(Result.Failure), Result.FailureDetail.IsEmpty() ? TEXT("") : TEXT(" Detail="), *Result.FailureDetail);
		break;
	}
}

// 연결 확인용 콘솔 명령. 서브시스템 존재 여부만 찍는다.
static FAutoConsoleCommandWithWorld GAgentWingmanPingCommand(
	TEXT("AgentWingman.Ping"),
	TEXT("AgentWingman 서브시스템이 있는지 로그로 확인한다."),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
	{
		const UGameInstance* GameInstance = World ? World->GetGameInstance() : nullptr;
		const UAIAgentSubsystem* Subsystem = GameInstance ? GameInstance->GetSubsystem<UAIAgentSubsystem>() : nullptr;
		UE_LOG(LogAgentWingman, Log, TEXT("AgentWingman.Ping: Subsystem=%s"), Subsystem ? TEXT("OK") : TEXT("None"));
	}));
