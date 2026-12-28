#include "AIAgentSpeechComponent.h"

#include "AIAgentGameStateComponent.h"
#include "AIAgentHttpProvider.h"
#include "AIAgentPlanSchema.h"
#include "AIAgentSettings.h"
#include "AIAgentSpeechSound.h"
#include "AIAgentSpeechText.h"
#include "AIAgentVoiceAudio.h"
#include "AIAgentVoiceComponent.h"
#include "AIController.h"
#include "AgentWingmanLog.h"
#include "Async/Async.h"
#include "Character/LyraHealthComponent.h"
#include "Components/AudioComponent.h"
#include "Containers/Ticker.h"
#include "Dom/JsonObject.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HttpModule.h"
#include "Interfaces/IHttpResponse.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundClass.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(AIAgentSpeechComponent)

static TAutoConsoleVariable<int32> CVarAgentWingmanVoiceReply(
	TEXT("AgentWingman.Voice.Reply"),
	-1,
	TEXT("동료가 대답을 소리 내어 말할지. 0 끔, 1 켬, -1이면 설정의 bReplyVoiceEnabled."));

static TAutoConsoleVariable<FString> CVarAgentWingmanVoiceReplyServerUrl(
	TEXT("AgentWingman.Voice.ReplyServerUrl"),
	TEXT(""),
	TEXT("음성 합성 서버 주소를 잠시 바꾼다. 비우면 설정의 ReplyVoiceServerUrl. 이 PC의 주소만 된다."));

namespace AgentWingman::SpeechPrivate
{
	/** 넘긴 소리가 장치까지 가는 시간. 남은 소리가 없으면 이만큼 기다렸다가 끝낸다. */
	constexpr double DrainSeconds = 0.25;

	double GetMs(double FromSeconds, double ToSeconds)
	{
		return (ToSeconds - FromSeconds) * 1000.0;
	}

	bool IsReplyVoiceOn()
	{
		const int32 Override = CVarAgentWingmanVoiceReply.GetValueOnGameThread();
		return Override < 0 ? GetDefault<UAIAgentSettings>()->bReplyVoiceEnabled : Override > 0;
	}
}

UAIAgentSpeechComponent::UAIAgentSpeechComponent(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = false;
}

UAIAgentSpeechComponent* UAIAgentSpeechComponent::FindLocal(const UWorld* World)
{
	const UGameInstance* GameInstance = World ? World->GetGameInstance() : nullptr;
	const APlayerController* PlayerController = GameInstance ? GameInstance->GetFirstLocalPlayerController(World) : nullptr;
	return PlayerController ? PlayerController->FindComponentByClass<UAIAgentSpeechComponent>() : nullptr;
}

void UAIAgentSpeechComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	Stop(TEXT("Ended"));
	Super::EndPlay(EndPlayReason);
}

void UAIAgentSpeechComponent::HandleNewCommand(int32 RequestId)
{
	NewestRequestId = RequestId;
	Stop(TEXT("NewCommand"));
}

void UAIAgentSpeechComponent::HandlePlayerTalking()
{
	Stop(TEXT("PlayerTalking"));
}

bool UAIAgentSpeechComponent::IsPlayerTalking() const
{
	const AActor* Owner = GetOwner();
	const UAIAgentVoiceComponent* Voice = Owner ? Owner->FindComponentByClass<UAIAgentVoiceComponent>() : nullptr;
	return Voice && Voice->IsHearing();
}

bool UAIAgentSpeechComponent::IsWingmanAlive() const
{
	const UWorld* World = GetWorld();
	const AGameStateBase* GameState = World ? World->GetGameState() : nullptr;
	const UAIAgentGameStateComponent* GameStateComponent = GameState ? GameState->FindComponentByClass<UAIAgentGameStateComponent>() : nullptr;
	const AAIController* Wingman = GameStateComponent ? GameStateComponent->GetWingmanController() : nullptr;
	const ULyraHealthComponent* Health = Wingman ? ULyraHealthComponent::FindHealthComponent(Wingman->GetPawn()) : nullptr;
	return Health && !Health->IsDeadOrDying();
}

void UAIAgentSpeechComponent::Say(int32 RequestId, const FString& Text, double ReceivedSeconds)
{
	using namespace AgentWingman::SpeechPrivate;

	if (Text.IsEmpty() || RequestId < NewestRequestId || !HasAuthority() || !IsReplyVoiceOn())
	{
		return;
	}
	Stop(TEXT("Replaced"));

	const int32 SpeechId = Current.SpeechId + 1;
	Current = AgentWingman::Metrics::FSpeechEntry();
	Current.SpeechId = SpeechId;
	Current.RequestId = RequestId;
	Current.Text = Text;
	CommandSeconds = ReceivedSeconds;
	ReplySeconds = FPlatformTime::Seconds();
	EmptySeconds = 0.0;
	EndResult = TEXT("Spoken");
	bActive = true;

	if (IsPlayerTalking())
	{
		Finish(TEXT("PlayerTalking"));
		return;
	}
	if (!IsWingmanAlive())
	{
		Finish(TEXT("WingmanDead"));
		return;
	}

	PartsLeft = AgentWingman::Speech::SplitForSpeech(Text);
	SetComponentTickEnabled(true);
	RequestNextPart();
}

void UAIAgentSpeechComponent::RequestNextPart()
{
	const FString Text = PartsLeft[0];
	PartsLeft.RemoveAt(0);
	bPreparing = true;

	const UAIAgentSettings* Settings = GetDefault<UAIAgentSettings>();
	FString Url = CVarAgentWingmanVoiceReplyServerUrl.GetValueOnGameThread();
	if (Url.IsEmpty())
	{
		Url = Settings->ReplyVoiceServerUrl;
	}
	// AgentWingman.AllowCloud는 보지 않는다. 대답은 어떤 설정에서도 이 PC 밖의 합성기로 보내지 않는다.
	if (!FAIAgentHttpProvider::IsLocalHostUrl(Url))
	{
		FailPart(TEXT("NotLocal"));
		return;
	}
	Url.RemoveFromEnd(TEXT("/"));

	const TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
	Body->SetStringField(TEXT("input"), Text);
	Body->SetStringField(TEXT("lang"), AgentWingman::Speech::GetLanguage(Text));
	Body->SetStringField(TEXT("response_format"), TEXT("wav"));

	const FHttpRequestRef Request = FHttpModule::Get().CreateRequest();
	Request->SetURL(Url + TEXT("/v1/audio/speech"));
	Request->SetVerb(TEXT("POST"));
	Request->SetHeader(TEXT("Content-Type"), TEXT("application/json; charset=utf-8"));
	Request->SetContentAsString(AgentWingman::PlanSchema::JsonObjectToCondensedString(Body));
	// ini에 0을 적으면 제한이 없어지므로 1초보다 짧게 두지 않는다.
	const float TimeoutSeconds = FMath::Max(1.f, Settings->ReplyVoiceTimeoutSeconds);
	Request->SetTimeout(TimeoutSeconds);
	Request->SetActivityTimeout(TimeoutSeconds);
	const TWeakObjectPtr<UAIAgentSpeechComponent> WeakThis(this);
	const int32 SpeechId = Current.SpeechId;
	Request->OnProcessRequestComplete().BindLambda([WeakThis, SpeechId](FHttpRequestPtr Completed, FHttpResponsePtr Response, bool bSucceeded)
	{
		UAIAgentSpeechComponent* This = IsInGameThread() ? WeakThis.Get() : nullptr;
		if (This)
		{
			This->HandleResponse(SpeechId, Completed, Response, bSucceeded);
		}
	});

	HttpRequest = Request;
	UE_LOG(LogAgentWingman, Log, TEXT("Speech %d requested: Request=%d Text=\"%s\""), SpeechId, Current.RequestId, *Text);
	// 시작하지 못하면 엔진이 이 호출 안에서 완료를 부를 수 있다. 그때는 이미 끝난 상태라 다시 처리하지 않는다.
	if (!Request->ProcessRequest() && HttpRequest == Request)
	{
		Request->OnProcessRequestComplete().Unbind();
		HttpRequest.Reset();
		FailPart(TEXT("ServerOff"));
	}
}

void UAIAgentSpeechComponent::HandleResponse(int32 SpeechId, FHttpRequestPtr Request, FHttpResponsePtr Response, bool bSucceeded)
{
	if (!bActive || SpeechId != Current.SpeechId)
	{
		return;
	}
	HttpRequest.Reset();
	if (Current.HttpMs < 0.0)
	{
		Current.HttpMs = AgentWingman::SpeechPrivate::GetMs(ReplySeconds, FPlatformTime::Seconds());
	}
	if (!bSucceeded || !Response.IsValid())
	{
		FailPart(Request.IsValid() && Request->GetFailureReason() == EHttpFailureReason::TimedOut ? TEXT("TimedOut") : TEXT("ServerOff"));
		return;
	}
	if (!EHttpResponseCodes::IsOk(Response->GetResponseCode()))
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("Speech %d: HTTP %d from the reply voice server"), SpeechId, Response->GetResponseCode());
		FailPart(TEXT("BadResponse"));
		return;
	}

	// 소리 다듬기는 게임 화면이 끊기지 않게 뒤 스레드에서 하고, 결과만 게임 스레드로 가져온다.
	const TWeakObjectPtr<UAIAgentSpeechComponent> WeakThis(this);
	AsyncTask(ENamedThreads::AnyBackgroundThreadNormalTask, [WeakThis, SpeechId, Response]()
	{
		AgentWingman::Voice::FAudio Heard;
		TArray<int16> Samples;
		if (AgentWingman::Voice::ReadWav(Response->GetContent(), Heard))
		{
			Samples = AgentWingman::Voice::MakeSpeechSamples(Heard);
		}
		AsyncTask(ENamedThreads::GameThread, [WeakThis, SpeechId, SampleRate = Heard.SampleRate, Samples = MoveTemp(Samples)]()
		{
			if (UAIAgentSpeechComponent* This = WeakThis.Get())
			{
				This->PlayPart(SpeechId, Samples, SampleRate);
			}
		});
	});
}

void UAIAgentSpeechComponent::PlayPart(int32 SpeechId, const TArray<int16>& Samples, int32 SampleRate)
{
	if (!bActive || SpeechId != Current.SpeechId)
	{
		return;
	}
	if (Samples.IsEmpty() || (Sound && Sound->GetSampleRateForCurrentPlatform() != SampleRate))
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("Speech %d: cannot read the audio from the reply voice server"), SpeechId);
		FailPart(TEXT("BadResponse"));
		return;
	}
	bPreparing = false;
	Current.AudioMs = FMath::Max(0.0, Current.AudioMs) + Samples.Num() * 1000.0 / SampleRate;
	const bool bFirst = !Sound;
	if (bFirst)
	{
		Sound = NewObject<UAIAgentSpeechSound>(this);
		Sound->SetSampleRate(SampleRate);
	}
	if (EmptySeconds > 0.0)
	{
		Current.GapMs += AgentWingman::SpeechPrivate::GetMs(EmptySeconds, FPlatformTime::Seconds());
	}
	Sound->QueueAudio(reinterpret_cast<const uint8*>(Samples.GetData()), Samples.Num() * sizeof(int16));
	EmptySeconds = 0.0;

	if (bFirst)
	{
		Current.ReadyMs = AgentWingman::SpeechPrivate::GetMs(ReplySeconds, FPlatformTime::Seconds());
		const UAIAgentSettings* Settings = GetDefault<UAIAgentSettings>();
		Sound->SoundClassObject = Settings->ReplyVoiceSoundClass.LoadSynchronous();
		Audio = UGameplayStatics::CreateSound2D(this, Sound, Settings->ReplyVoiceVolume, 1.f, 0.f, nullptr, false, /*bAutoDestroy=*/false);
		if (!Audio)
		{
			// 소리 장치가 없다.
			Finish(TEXT("NoAudioDevice"));
			return;
		}
		Audio->Play();
	}
	if (!PartsLeft.IsEmpty())
	{
		RequestNextPart();
	}
}

void UAIAgentSpeechComponent::FailPart(const TCHAR* Result)
{
	bPreparing = false;
	PartsLeft.Reset();
	EndResult = Result;
	if (!Sound)
	{
		Finish(Result);
	}
}

void UAIAgentSpeechComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	if (!bActive)
	{
		return;
	}
	if (!IsWingmanAlive())
	{
		Stop(TEXT("WingmanDead"));
		return;
	}
	if (!Sound)
	{
		return;
	}
	const double Now = FPlatformTime::Seconds();
	if (Current.FirstSoundMs < 0.0 && Sound->PlayState->FirstSeconds > 0.0)
	{
		Current.FirstSoundMs = AgentWingman::SpeechPrivate::GetMs(CommandSeconds, Sound->PlayState->FirstSeconds);
		Current.ReplyToSoundMs = AgentWingman::SpeechPrivate::GetMs(ReplySeconds, Sound->PlayState->FirstSeconds);
		UE_LOG(LogAgentWingman, Log, TEXT("Speech %d started: FirstSoundMs=%.0f ReplyToSoundMs=%.0f"), Current.SpeechId, Current.FirstSoundMs, Current.ReplyToSoundMs);
	}
	if (Sound->GetAvailableAudioByteCount() > 0)
	{
		EmptySeconds = 0.0;
	}
	else if (EmptySeconds == 0.0)
	{
		EmptySeconds = Now;
	}
	if (!bPreparing && EmptySeconds > 0.0 && Now - EmptySeconds >= AgentWingman::SpeechPrivate::DrainSeconds)
	{
		Finish(EndResult);
	}
	// 장치가 도중에 사라지면 렌더 스레드가 소리를 가져가지 않는다. 그때도 끝낸다.
	else if (!bPreparing && Now - ReplySeconds > (Current.ReadyMs + Current.AudioMs + Current.GapMs) / 1000.0 + 5.0)
	{
		Finish(TEXT("NotPlayed"));
	}
}

void UAIAgentSpeechComponent::Stop(const TCHAR* Result)
{
	if (!bActive)
	{
		return;
	}
	const int32 SpeechId = Current.SpeechId;
	const TSharedPtr<AgentWingman::Speech::FPlayState, ESPMode::ThreadSafe> PlayState = Sound ? Sound->PlayState.ToSharedPtr() : nullptr;
	Finish(Result);
	if (PlayState)
	{
		// 멈추라고 한 뒤에도 렌더 스레드가 소리를 가져갔는지 잠시 뒤에 적는다.
		const double StopSeconds = FPlatformTime::Seconds();
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([SpeechId, PlayState, StopSeconds](float)
		{
			const double LastSeconds = PlayState->LastSeconds;
			UE_LOG(LogAgentWingman, Log, TEXT("Speech %d silent: LastSoundAfterStopMs=%.1f"), SpeechId,
				LastSeconds > 0.0 ? FMath::Max(0.0, AgentWingman::SpeechPrivate::GetMs(StopSeconds, LastSeconds)) : 0.0);
			return false;
		}), 0.4f);
	}
}

void UAIAgentSpeechComponent::Finish(const TCHAR* Result)
{
	using namespace AgentWingman::SpeechPrivate;

	bActive = false;
	bPreparing = false;
	PartsLeft.Reset();
	SetComponentTickEnabled(false);
	if (HttpRequest.IsValid())
	{
		HttpRequest->OnProcessRequestComplete().Unbind();
		HttpRequest->CancelRequest();
		HttpRequest.Reset();
	}
	if (Audio)
	{
		Audio->Stop();
		Audio->DestroyComponent();
		Audio = nullptr;
	}
	if (Sound)
	{
		const double FirstSeconds = Sound->PlayState->FirstSeconds;
		if (FirstSeconds > 0.0)
		{
			Current.FirstSoundMs = GetMs(CommandSeconds, FirstSeconds);
			Current.ReplyToSoundMs = GetMs(ReplySeconds, FirstSeconds);
		}
		Sound = nullptr;
	}
	Current.Result = Result;
	UE_LOG(LogAgentWingman, Log, TEXT("Speech %d finished: Result=%s Request=%d HttpMs=%.0f ReadyMs=%.0f FirstSoundMs=%.0f ReplyToSoundMs=%.0f AudioMs=%.0f GapMs=%.0f Text=\"%s\""),
		Current.SpeechId, Result, Current.RequestId, Current.HttpMs, Current.ReadyMs, Current.FirstSoundMs, Current.ReplyToSoundMs, Current.AudioMs, Current.GapMs, *Current.Text);
	AgentWingman::Metrics::AppendSpeech(Current);
}
