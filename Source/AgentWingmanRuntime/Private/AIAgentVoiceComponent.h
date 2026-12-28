// 음성 입력(M3.13): 키를 누르고 말하면 이 PC의 인식 서버(whisper-server)를 거쳐 글로 친 명령과 같은 길로 보낸다.
// UAIAgentCommandComponent가 플레이어 컨트롤러에 만든다. 권한이 있는 이 PC의 플레이어에서만 동작한다(원격 클라이언트는 M6).
// 화면 아래 가운데의 두 줄(내 말, 동료의 말)도 여기서 맡는다. 동료의 말은 음성 입력을 쓰지 않아도 보인다.
// 소리는 메모리에만 두고, 이 PC가 아닌 주소로는 보내지 않는다. 음성이 실패해도 하던 행동과 글 명령에는 영향이 없다.

#pragma once

#include "AIAgentMetrics.h"
#include "AIAgentVoiceAudio.h"
#include "AIAgentVoiceCapture.h"
#include "Components/ControllerComponent.h"
#include "Interfaces/IHttpRequest.h"
#include "AIAgentVoiceComponent.generated.h"

class UAIAgentVoiceWidget;

enum class EAIAgentVoiceState : uint8
{
	Idle,
	/** 키를 누르고 있다. */
	Listening,
	Recognizing,
};

UCLASS()
class UAIAgentVoiceComponent : public UControllerComponent
{
	GENERATED_BODY()

public:
	UAIAgentVoiceComponent(const FObjectInitializer& ObjectInitializer);

	/** 이 PC의 플레이어에게 붙은 것. 없으면 nullptr. */
	static UAIAgentVoiceComponent* FindLocal(const UWorld* World);

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	EAIAgentVoiceState GetState() const { return State; }

	/** 플레이어의 말을 듣거나 알아듣는 중. 이때 온 동료의 대답은 소리로 내지 않는다. 알아들은 명령을 보내는 순간은 뺀다(규칙 명령의 대답이 그 안에서 온다). */
	bool IsHearing() const { return State != EAIAgentVoiceState::Idle && !bSubmitting; }

	/** 화면에 보일 내 말 한 줄. 비어 있으면 보일 것이 없다. */
	const FString& GetDisplayText() const { return DisplayText; }
	bool IsDisplayProblem() const { return bDisplayProblem; }

	/**
	 * 동료의 말을 화면에 띄운다. 앞의 말을 대신하고, 소리 내어 말하는 중이면 다 말할 때까지 남는다.
	 * @param Text 비어 있으면 지운다.
	 */
	void ShowWingmanText(const FString& Text, double MinSeconds, bool bProblem);
	const FString& GetWingmanText() const { return WingmanText; }
	bool IsWingmanProblem() const { return bWingmanProblem; }

	/** 상태나 화면 글자가 바뀌었을 때. */
	FSimpleMulticastDelegate OnChanged;

protected:
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	void StartListening();
	/** 녹음을 끝내고 변환을 뒤 스레드로 보낸다. */
	void StopListening();
	void HandleConverted(int32 VoiceId, TArray<uint8>&& InWav, bool bHasVoice, int32 SpanMs);
	/** Wav를 인식 서버로 보낸다. */
	void SendToServer(const FString& Prompt);
	void HandleResponse(int32 VoiceId, FHttpRequestPtr Request, FHttpResponsePtr Response, bool bSucceeded);
	/** 말한 길이에 비해 글이 너무 길면 짧은 힌트로 한 번 더 묻고, 아니면 명령으로 보낸다. */
	void HandleHeardText(const FString& RawText);
	void SubmitHeardText(const FString& RawText);

	/** 음성 입력 하나를 끝낸다. 측정 줄은 여기서만 쓴다. */
	void Finish(const FString& Result, const FString& Message, bool bProblem);
	/** 진행 중인 녹음·인식을 버린다. 늦게 온 결과는 번호가 달라 쓰이지 않는다. */
	void DropCurrent(const TCHAR* Result);
	bool IsWingmanSpeaking() const;
	/** 위젯이 없으면 만들고 바뀐 글자를 알린다. */
	void RefreshDisplay();
	void SetState(EAIAgentVoiceState NewState, const FString& Message, bool bProblem, double DisplaySeconds);

	EAIAgentVoiceState State = EAIAgentVoiceState::Idle;
	FString DisplayText;
	bool bDisplayProblem = false;
	/** 화면 글자를 지울 시각(FPlatformTime::Seconds). 0이면 지우지 않는다. */
	double DisplayEndSeconds = 0.0;
	FString WingmanText;
	bool bWingmanProblem = false;
	/** 동료의 말을 지울 수 있는 가장 이른 시각(FPlatformTime::Seconds). */
	double WingmanEndSeconds = 0.0;

	bool bKeyWasDown = false;
	double PressSeconds = 0.0;
	double ReleaseSeconds = 0.0;
	double SendSeconds = 0.0;
	TUniquePtr<IAIAgentVoiceSource> Source;
	FHttpRequestPtr HttpRequest;
	/** 인식 중인 소리. 끝나면 비운다. */
	TArray<uint8> Wav;
	/** 알아들은 명령을 보내는 호출 안. */
	bool bSubmitting = false;
	/** 짧은 힌트로 다시 묻는 중. 처음 받은 글은 Current.FirstText에 있다. */
	bool bRechecking = false;
	/** 지금 음성의 측정 값. VoiceId는 누를 때마다 하나씩 커진다. */
	AgentWingman::Metrics::FVoiceEntry Current;

	UPROPERTY(Transient)
	TObjectPtr<UAIAgentVoiceWidget> Widget;
};
