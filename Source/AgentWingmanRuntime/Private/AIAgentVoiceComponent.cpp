#include "AIAgentVoiceComponent.h"

#include "AIAgentCommandComponent.h"
#include "AIAgentGameStateComponent.h"
#include "AIAgentHttpProvider.h"
#include "AIAgentSettings.h"
#include "AIAgentRules.h"
#include "AIAgentSpeechComponent.h"
#include "AIAgentVoiceText.h"
#include "AIAgentVoiceWidget.h"
#include "AgentWingmanLog.h"
#include "Async/Async.h"
#include "Blueprint/UserWidget.h"
#include "Dom/JsonObject.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "HttpModule.h"
#include "Interfaces/IHttpResponse.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(AIAgentVoiceComponent)

static TAutoConsoleVariable<FString> CVarAgentWingmanVoiceServerUrl(
	TEXT("AgentWingman.Voice.ServerUrl"),
	TEXT(""),
	TEXT("음성 인식 서버 주소를 잠시 바꾼다. 비우면 설정의 VoiceServerUrl. 이 PC의 주소만 된다."));

#if !(UE_BUILD_SHIPPING || UE_BUILD_TEST)
static TAutoConsoleVariable<FString> CVarAgentWingmanVoiceFile(
	TEXT("AgentWingman.Voice.File"),
	TEXT(""),
	TEXT("시험용: 마이크 대신 이 WAV 파일(16비트 PCM)을 말한 것으로 본다. 비우면 마이크."));
#endif

namespace AgentWingman::VoicePrivate
{
	constexpr double AcceptedDisplaySeconds = 4.0;
	constexpr double ProblemDisplaySeconds = 5.0;

	double MsSince(double StartSeconds)
	{
		return (FPlatformTime::Seconds() - StartSeconds) * 1000.0;
	}

	const TCHAR* GetStateName(EAIAgentVoiceState State)
	{
		switch (State)
		{
		case EAIAgentVoiceState::Listening: return TEXT("Listening");
		case EAIAgentVoiceState::Recognizing: return TEXT("Recognizing");
		case EAIAgentVoiceState::Idle:
		default: return TEXT("Idle");
		}
	}

	void AppendUtf8(TArray<uint8>& Out, const FString& Text)
	{
		const FTCHARToUTF8 Utf8(*Text);
		Out.Append(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
	}

	void AppendField(TArray<uint8>& Out, const FString& Boundary, const TCHAR* Name, const FString& Value)
	{
		AppendUtf8(Out, FString::Printf(TEXT("--%s\r\nContent-Disposition: form-data; name=\"%s\"\r\n\r\n%s\r\n"), *Boundary, Name, *Value));
	}

	/** 거절 이유를 화면에 보일 말로. */
	FString DescribeRejection(const AgentWingman::Voice::FHeard& Heard)
	{
		FString Number;
		if (Heard.RejectReason.Split(TEXT(":"), nullptr, &Number))
		{
			return FString::Printf(TEXT("%s번 거점은 없음: \"%s\""), *Number, *Heard.Text);
		}
		if (Heard.RejectReason == TEXT("NotCommand"))
		{
			return FString::Printf(TEXT("명령으로 알아듣지 못함: \"%s\""), *Heard.Text);
		}
		return TEXT("알아듣지 못함");
	}
}

UAIAgentVoiceComponent::UAIAgentVoiceComponent(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
}

UAIAgentVoiceComponent* UAIAgentVoiceComponent::FindLocal(const UWorld* World)
{
	const UGameInstance* GameInstance = World ? World->GetGameInstance() : nullptr;
	const APlayerController* PlayerController = GameInstance ? GameInstance->GetFirstLocalPlayerController(World) : nullptr;
	return PlayerController ? PlayerController->FindComponentByClass<UAIAgentVoiceComponent>() : nullptr;
}

void UAIAgentVoiceComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	const APlayerController* PlayerController = GetController<APlayerController>();
	if (!PlayerController || !PlayerController->IsLocalController() || !HasAuthority())
	{
		return;
	}

	// 입력을 가로채지 않고 키 상태만 읽는다. 창 포커스를 잃으면 엔진이 키를 비우므로(FlushPressedKeys) 뗀 것으로 처리된다.
	const UAIAgentSettings* Settings = GetDefault<UAIAgentSettings>();
	const bool bKeyDown = Settings->VoiceTalkKey.IsValid() && PlayerController->IsInputKeyDown(Settings->VoiceTalkKey);
	const bool bPressed = bKeyDown && !bKeyWasDown;
	bKeyWasDown = bKeyDown;

	if (State == EAIAgentVoiceState::Listening)
	{
		// 최대 길이에서 끊긴 뒤 계속 누르고 있어도 다시 시작하지 않는다(뗐다가 다시 눌러야 한다).
		if (!bKeyDown || FPlatformTime::Seconds() - PressSeconds >= Settings->VoiceMaxSeconds)
		{
			StopListening();
		}
	}
	else if (bPressed)
	{
		StartListening();
	}

	if (!WingmanText.IsEmpty() && FPlatformTime::Seconds() >= WingmanEndSeconds && !IsWingmanSpeaking())
	{
		ShowWingmanText(FString(), 0.0, false);
	}
	// 알아들은 말은 동료의 대답과 함께 읽히도록 대답이 있는 동안 남긴다.
	if (DisplayEndSeconds > 0.0 && FPlatformTime::Seconds() >= DisplayEndSeconds && (bDisplayProblem || WingmanText.IsEmpty()))
	{
		SetState(State, FString(), false, 0.0);
	}
}

void UAIAgentVoiceComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	DropCurrent(TEXT("Ended"));
	if (Widget)
	{
		Widget->RemoveFromParent();
		Widget = nullptr;
	}
	Super::EndPlay(EndPlayReason);
}

void UAIAgentVoiceComponent::StartListening()
{
	// 인식 중에 다시 누르면 앞 음성은 버리고 새로 듣는다.
	DropCurrent(TEXT("Replaced"));
	// 동료의 말이 녹음되지 않게 마이크를 열기 전에 멈춘다.
	if (UAIAgentSpeechComponent* Speech = GetOwner()->FindComponentByClass<UAIAgentSpeechComponent>())
	{
		Speech->HandlePlayerTalking();
	}

	const int32 VoiceId = Current.VoiceId + 1;
	Current = AgentWingman::Metrics::FVoiceEntry();
	Current.VoiceId = VoiceId;
	PressSeconds = FPlatformTime::Seconds();
	ReleaseSeconds = PressSeconds;

	FString FilePath;
#if !(UE_BUILD_SHIPPING || UE_BUILD_TEST)
	FilePath = CVarAgentWingmanVoiceFile.GetValueOnGameThread();
#endif
	Source = FilePath.IsEmpty() ? AgentWingman::Voice::MakeMicrophoneSource(GetDefault<UAIAgentSettings>()->VoiceMaxSeconds) : AgentWingman::Voice::MakeFileSource(FilePath);
	const bool bStarted = Source->Start();
	Current.OpenMs = AgentWingman::VoicePrivate::MsSince(PressSeconds);
	if (!bStarted)
	{
		Source.Reset();
		Finish(TEXT("MicFailed"), TEXT("마이크를 열 수 없음"), true);
		return;
	}
	SetState(EAIAgentVoiceState::Listening, TEXT("듣는 중..."), false, 0.0);
}

void UAIAgentVoiceComponent::StopListening()
{
	const UAIAgentSettings* Settings = GetDefault<UAIAgentSettings>();
	ReleaseSeconds = FPlatformTime::Seconds();
	AgentWingman::Voice::FAudio Audio = Source->Stop();
	const double FirstAudioSeconds = Source->GetFirstAudioSeconds();
	Source.Reset();

	Current.RecordMs = Audio.GetSeconds() * 1000.0;
	Current.FirstAudioMs = FirstAudioSeconds > 0.0 ? (FirstAudioSeconds - PressSeconds) * 1000.0 : -1.0;
	if (Audio.Samples.IsEmpty() && ReleaseSeconds - PressSeconds >= 1.0)
	{
		// 1초를 눌렀는데도 소리가 하나도 없으면 장치 문제다. 더 짧으면 장치가 켜지기 전에 뗀 것일 수 있다.
		Finish(TEXT("NoAudio"), TEXT("마이크에서 소리가 들어오지 않음"), true);
		return;
	}
	if (Audio.GetSeconds() < Settings->VoiceMinSeconds)
	{
		Finish(TEXT("TooShort"), TEXT("너무 짧음: 누르고 있는 동안 말해 주세요"), true);
		return;
	}

	SetState(EAIAgentVoiceState::Recognizing, TEXT("인식 중..."), false, 0.0);

	// 변환은 게임 화면이 끊기지 않게 뒤 스레드에서 하고, 결과만 게임 스레드로 가져온다.
	const TWeakObjectPtr<UAIAgentVoiceComponent> WeakThis(this);
	AsyncTask(ENamedThreads::AnyBackgroundThreadNormalTask, [WeakThis, VoiceId = Current.VoiceId, MinVoicedMs = Settings->VoiceMinVoicedMs, Audio = MoveTemp(Audio)]()
	{
		const TArray<float> Mono = AgentWingman::Voice::ToMono16k(Audio);
		int32 SpanMs = 0;
		const bool bHasVoice = AgentWingman::Voice::MeasureVoicedMs(Mono, 0, &SpanMs) >= MinVoicedMs;
		TArray<uint8> Wav;
		if (bHasVoice)
		{
			Wav = AgentWingman::Voice::MakeWav(Mono);
		}
		AsyncTask(ENamedThreads::GameThread, [WeakThis, VoiceId, bHasVoice, SpanMs, Wav = MoveTemp(Wav)]() mutable
		{
			if (UAIAgentVoiceComponent* This = WeakThis.Get())
			{
				This->HandleConverted(VoiceId, MoveTemp(Wav), bHasVoice, SpanMs);
			}
		});
	});
}

void UAIAgentVoiceComponent::HandleConverted(int32 VoiceId, TArray<uint8>&& InWav, bool bHasVoice, int32 SpanMs)
{
	if (State != EAIAgentVoiceState::Recognizing || VoiceId != Current.VoiceId)
	{
		return;
	}
	Current.ConvertMs = AgentWingman::VoicePrivate::MsSince(ReleaseSeconds);
	if (!bHasVoice)
	{
		Finish(TEXT("NoVoice"), TEXT("말소리가 없음"), true);
		return;
	}
	Current.SpanMs = SpanMs;
	Wav = MoveTemp(InWav);
	SendToServer(GetDefault<UAIAgentSettings>()->VoicePrompt);
}

void UAIAgentVoiceComponent::SendToServer(const FString& Prompt)
{
	using namespace AgentWingman::VoicePrivate;

	const UAIAgentSettings* Settings = GetDefault<UAIAgentSettings>();
	FString Url = CVarAgentWingmanVoiceServerUrl.GetValueOnGameThread();
	if (Url.IsEmpty())
	{
		Url = Settings->VoiceServerUrl;
	}
	// AgentWingman.AllowCloud는 보지 않는다. 목소리는 어떤 설정에서도 이 PC 밖으로 보내지 않는다.
	if (!FAIAgentHttpProvider::IsLocalHostUrl(Url))
	{
		Finish(TEXT("NotLocal"), TEXT("인식 서버 주소가 이 PC가 아님"), true);
		return;
	}
	Url.RemoveFromEnd(TEXT("/"));

	const FString Boundary = TEXT("AgentWingman") + FGuid::NewGuid().ToString();
	TArray<uint8> Body;
	Body.Reserve(Wav.Num() + 2048);
	AppendField(Body, Boundary, TEXT("response_format"), TEXT("json"));
	AppendField(Body, Boundary, TEXT("temperature"), TEXT("0"));
	AppendField(Body, Boundary, TEXT("language"), Settings->VoiceLanguage);
	AppendField(Body, Boundary, TEXT("audio_ctx"), FString::FromInt(Settings->VoiceAudioContext));
	AppendField(Body, Boundary, TEXT("prompt"), Prompt);
	AppendUtf8(Body, FString::Printf(TEXT("--%s\r\nContent-Disposition: form-data; name=\"file\"; filename=\"voice.wav\"\r\nContent-Type: audio/wav\r\n\r\n"), *Boundary));
	Body.Append(Wav);
	AppendUtf8(Body, FString::Printf(TEXT("\r\n--%s--\r\n"), *Boundary));

	const FHttpRequestRef Request = FHttpModule::Get().CreateRequest();
	Request->SetURL(Url + TEXT("/inference"));
	Request->SetVerb(TEXT("POST"));
	Request->SetHeader(TEXT("Content-Type"), TEXT("multipart/form-data; boundary=") + Boundary);
	Request->SetContent(MoveTemp(Body));
	Request->SetTimeout(Settings->VoiceTimeoutSeconds);
	Request->SetActivityTimeout(Settings->VoiceTimeoutSeconds);
	const TWeakObjectPtr<UAIAgentVoiceComponent> WeakThis(this);
	const int32 VoiceId = Current.VoiceId;
	Request->OnProcessRequestComplete().BindLambda([WeakThis, VoiceId](FHttpRequestPtr Completed, FHttpResponsePtr Response, bool bSucceeded)
	{
		if (!IsInGameThread())
		{
			UE_LOG(LogAgentWingman, Warning, TEXT("Voice %d discarded: off game thread"), VoiceId);
			return;
		}
		if (UAIAgentVoiceComponent* This = WeakThis.Get())
		{
			This->HandleResponse(VoiceId, Completed, Response, bSucceeded);
		}
	});

	HttpRequest = Request;
	SendSeconds = FPlatformTime::Seconds();
	UE_LOG(LogAgentWingman, Log, TEXT("Voice %d %s: Seconds=%.2f SpanMs=%d ConvertMs=%.1f"), VoiceId, bRechecking ? TEXT("sent again") : TEXT("sent"), Current.RecordMs / 1000.0, Current.SpanMs, Current.ConvertMs);
	// 시작하지 못하면 엔진이 이 호출 안에서 완료를 부를 수 있다. 그때는 이미 끝난 상태라 다시 처리하지 않는다.
	if (!Request->ProcessRequest() && HttpRequest == Request)
	{
		Request->OnProcessRequestComplete().Unbind();
		if (bRechecking)
		{
			SubmitHeardText(Current.FirstText);
			return;
		}
		Finish(TEXT("ServerOff"), TEXT("음성 인식 꺼짐: 인식 서버를 켜 주세요"), true);
	}
}

void UAIAgentVoiceComponent::HandleResponse(int32 VoiceId, FHttpRequestPtr Request, FHttpResponsePtr Response, bool bSucceeded)
{
	if (State != EAIAgentVoiceState::Recognizing || VoiceId != Current.VoiceId)
	{
		UE_LOG(LogAgentWingman, Log, TEXT("Voice %d discarded: late response"), VoiceId);
		return;
	}
	Current.HttpMs = AgentWingman::VoicePrivate::MsSince(SendSeconds);
	if (bRechecking && (!bSucceeded || !Response.IsValid()))
	{
		// 다시 묻다가 실패하면 처음 받은 글을 쓴다.
		SubmitHeardText(Current.FirstText);
		return;
	}

	if (!bSucceeded || !Response.IsValid())
	{
		if (Request.IsValid() && Request->GetFailureReason() == EHttpFailureReason::TimedOut)
		{
			Finish(TEXT("TimedOut"), TEXT("음성 인식이 너무 오래 걸림"), true);
		}
		else
		{
			Finish(TEXT("ServerOff"), TEXT("음성 인식 꺼짐: 인식 서버를 켜 주세요"), true);
		}
		return;
	}

	TSharedPtr<FJsonObject> Root;
	FString Text;
	const bool bParsed = EHttpResponseCodes::IsOk(Response->GetResponseCode())
		&& FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Response->GetContentAsString()), Root)
		&& Root.IsValid() && Root->TryGetStringField(TEXT("text"), Text);
	if (!bParsed)
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("Voice %d: unexpected answer from the speech server (HTTP %d)"), VoiceId, Response->GetResponseCode());
		if (bRechecking)
		{
			SubmitHeardText(Current.FirstText);
			return;
		}
		Finish(TEXT("BadResponse"), TEXT("인식 서버의 답을 읽지 못함"), true);
		return;
	}
	HandleHeardText(Text);
}

void UAIAgentVoiceComponent::HandleHeardText(const FString& RawText)
{
	const UAIAgentSettings* Settings = GetDefault<UAIAgentSettings>();
	if (bRechecking)
	{
		// 짧은 규칙 명령으로 들렸을 때만 바꾼다. 진짜 긴 문장은 짧은 힌트로 물으면 엉뚱한 글이 된다.
		const bool bShortCommand = !AgentWingman::Voice::LooksInvented(RawText) && !AgentWingman::Rules::FindSimilarPhrase(AgentWingman::Voice::Polish(RawText)).IsEmpty();
		UE_LOG(LogAgentWingman, Log, TEXT("Voice %d rechecked: First=\"%s\" Second=\"%s\" Use=%s"), Current.VoiceId, *Current.FirstText.Replace(TEXT("\n"), TEXT(" ")), *RawText.TrimStartAndEnd().Replace(TEXT("\n"), TEXT(" ")), bShortCommand ? TEXT("Second") : TEXT("First"));
		SubmitHeardText(bShortCommand ? RawText : Current.FirstText);
		return;
	}
	if (!Settings->VoiceShortPrompt.IsEmpty() && !AgentWingman::Voice::LooksInvented(RawText) && AgentWingman::Voice::IsTooLongForSpeech(AgentWingman::Voice::Polish(RawText), Current.SpanMs, Settings->VoiceMinMsPerSyllable))
	{
		bRechecking = true;
		Current.FirstText = RawText.TrimStartAndEnd();
		SendToServer(Settings->VoiceShortPrompt);
		return;
	}
	SubmitHeardText(RawText);
}

void UAIAgentVoiceComponent::SubmitHeardText(const FString& RawText)
{
	using namespace AgentWingman::VoicePrivate;

	const UWorld* World = GetWorld();
	const AGameStateBase* GameState = World ? World->GetGameState() : nullptr;
	const UAIAgentGameStateComponent* GameStateComponent = GameState ? GameState->FindComponentByClass<UAIAgentGameStateComponent>() : nullptr;
	const UAIAgentSettings* Settings = GetDefault<UAIAgentSettings>();
	const AgentWingman::Voice::FHeard Heard = AgentWingman::Voice::Interpret(RawText,
		GameStateComponent ? GameStateComponent->GetControlPointCount() : 0, Settings->VoiceCommandWords);
	Current.RawText = RawText.TrimStartAndEnd();
	Current.Text = Heard.Text;
	Current.TextMs = MsSince(ReleaseSeconds);
	// 명령 낱말이 없는 말은 잡담으로 보낸다. 이 길로는 동료가 움직이지 않으므로 잘못 들어도 엉뚱한 말로 끝난다.
	const bool bChat = Heard.RejectReason == TEXT("NotCommand") && Settings->bChatEnabled && !AgentWingman::Voice::HasIgnoredPhrase(Heard.Text, Settings->ChatIgnorePhrases);
	if (bChat && GameStateComponent && GameStateComponent->IsChatTooSoon())
	{
		Finish(TEXT("ChatTooSoon"), TEXT("조금 있다가 다시 말해 줘"), true);
		return;
	}
	if (!bChat && !Heard.RejectReason.IsEmpty())
	{
		Finish(Heard.RejectReason, DescribeRejection(Heard), true);
		return;
	}

	const AActor* Owner = GetOwner();
	UAIAgentCommandComponent* CommandComponent = Owner ? Owner->FindComponentByClass<UAIAgentCommandComponent>() : nullptr;
	{
		const TGuardValue<bool> Submitting(bSubmitting, true);
		Current.RequestId = !CommandComponent ? 0 : bChat ? CommandComponent->SubmitUserChat(Heard.Text) : CommandComponent->SubmitUserCommand(Heard.Text);
	}
	if (Current.RequestId == 0)
	{
		Finish(TEXT("NotAccepted"), TEXT("명령을 보낼 수 없음"), true);
		return;
	}
	Current.CommandMs = MsSince(ReleaseSeconds);
	Finish(bChat ? TEXT("Chat") : TEXT("Accepted"), FString::Printf(TEXT("나: %s%s"), *Heard.Text,
		Heard.Note.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(" (%s)"), *Heard.Note)), false);
}

void UAIAgentVoiceComponent::Finish(const FString& Result, const FString& Message, bool bProblem)
{
	HttpRequest.Reset();
	Wav.Empty();
	bRechecking = false;
	Current.Result = Result;
	UE_LOG(LogAgentWingman, Log, TEXT("Voice %d finished: Result=%s Request=%d OpenMs=%.0f FirstAudioMs=%.0f RecordMs=%.0f TextMs=%.0f Raw=\"%s\" Text=\"%s\""),
		Current.VoiceId, *Result, Current.RequestId, Current.OpenMs, Current.FirstAudioMs, Current.RecordMs, Current.TextMs, *Current.RawText, *Current.Text);
	AgentWingman::Metrics::AppendVoice(Current);
	SetState(EAIAgentVoiceState::Idle, Message, bProblem, bProblem ? AgentWingman::VoicePrivate::ProblemDisplaySeconds : AgentWingman::VoicePrivate::AcceptedDisplaySeconds);
}

void UAIAgentVoiceComponent::DropCurrent(const TCHAR* Result)
{
	if (State == EAIAgentVoiceState::Idle)
	{
		return;
	}
	Source.Reset();
	if (HttpRequest.IsValid())
	{
		HttpRequest->OnProcessRequestComplete().Unbind();
		HttpRequest->CancelRequest();
	}
	Finish(Result, FString(), false);
}

void UAIAgentVoiceComponent::SetState(EAIAgentVoiceState NewState, const FString& Message, bool bProblem, double DisplaySeconds)
{
	State = NewState;
	DisplayText = Message;
	bDisplayProblem = bProblem;
	DisplayEndSeconds = DisplaySeconds > 0.0 && !Message.IsEmpty() ? FPlatformTime::Seconds() + DisplaySeconds : 0.0;
	UE_LOG(LogAgentWingman, Log, TEXT("Voice shown: %s | %s"), AgentWingman::VoicePrivate::GetStateName(State), *DisplayText);

	RefreshDisplay();
}

void UAIAgentVoiceComponent::ShowWingmanText(const FString& Text, double MinSeconds, bool bProblem)
{
	if (Text.IsEmpty() && WingmanText.IsEmpty())
	{
		return;
	}
	WingmanText = Text;
	bWingmanProblem = bProblem;
	WingmanEndSeconds = FPlatformTime::Seconds() + MinSeconds;
	RefreshDisplay();
}

bool UAIAgentVoiceComponent::IsWingmanSpeaking() const
{
	const AActor* Owner = GetOwner();
	const UAIAgentSpeechComponent* Speech = Owner ? Owner->FindComponentByClass<UAIAgentSpeechComponent>() : nullptr;
	return Speech && Speech->IsSpeaking();
}

void UAIAgentVoiceComponent::RefreshDisplay()
{
	if (!Widget && (!DisplayText.IsEmpty() || !WingmanText.IsEmpty()))
	{
		Widget = CreateWidget<UAIAgentVoiceWidget>(GetController<APlayerController>());
		if (Widget)
		{
			Widget->ShowFor(this);
		}
	}
	OnChanged.Broadcast();
}
