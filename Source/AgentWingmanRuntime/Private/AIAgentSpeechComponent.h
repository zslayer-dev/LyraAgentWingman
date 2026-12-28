// 동료의 대답을 소리 내어 말한다(M3.14). 이 PC의 합성 서버가 만든 소리를 거리와 관계없이(2D) 재생한다.
// UAIAgentCommandComponent가 플레이어 컨트롤러에 만든다. 권한이 있는 이 PC의 플레이어에서만 말한다(원격 클라이언트는 M6).
// 화면 글자와 행동은 이 컴포넌트를 기다리지 않는다. 서버가 꺼져 있거나 실패하면 조용히 글만 남는다.

#pragma once

#include "AIAgentMetrics.h"
#include "Components/ControllerComponent.h"
#include "Interfaces/IHttpRequest.h"
#include "AIAgentSpeechComponent.generated.h"

class UAIAgentSpeechSound;
class UAudioComponent;

UCLASS()
class UAIAgentSpeechComponent : public UControllerComponent
{
	GENERATED_BODY()

public:
	UAIAgentSpeechComponent(const FObjectInitializer& ObjectInitializer);

	/** 이 PC의 플레이어에게 붙은 것. 없으면 nullptr. */
	static UAIAgentSpeechComponent* FindLocal(const UWorld* World);

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	/** 대답을 준비하거나 말하는 중. */
	bool IsSpeaking() const { return bActive; }

	/** 새 명령이 접수됐다. 하던 말을 멈추고, 이보다 오래된 명령의 대답은 말하지 않는다. */
	void HandleNewCommand(int32 RequestId);

	/** 플레이어가 말하기 시작한다. 마이크를 열기 전에 불러야 동료의 말이 녹음되지 않는다. */
	void HandlePlayerTalking();

	/**
	 * 명령 하나에 대한 대답을 말한다.
	 * @param Text 읽을 글(AgentWingman::Speech). 비어 있으면 아무것도 하지 않는다.
	 * @param ReceivedSeconds 명령을 받은 시각(FPlatformTime::Seconds).
	 */
	void Say(int32 RequestId, const FString& Text, double ReceivedSeconds);

protected:
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	/** 남은 토막 중 첫 번째를 합성 서버에 보낸다. */
	void RequestNextPart();
	void HandleResponse(int32 SpeechId, FHttpRequestPtr Request, FHttpResponsePtr Response, bool bSucceeded);
	void PlayPart(int32 SpeechId, const TArray<int16>& Samples, int32 SampleRate);
	/** 토막 하나를 만들지 못했다. 이미 말하기 시작했으면 만들어 둔 데까지만 말한다. */
	void FailPart(const TCHAR* Result);

	/** 요청·변환·재생 중 무엇이든 버린다. 늦게 온 결과는 번호가 달라 쓰이지 않는다. */
	void Stop(const TCHAR* Result);
	/** 대답 하나를 끝낸다. 측정 줄은 여기서만 쓴다. */
	void Finish(const TCHAR* Result);
	bool IsPlayerTalking() const;
	bool IsWingmanAlive() const;

	/** 대답을 준비하거나 말하는 중. */
	bool bActive = false;
	int32 NewestRequestId = 0;
	double CommandSeconds = 0.0;
	double ReplySeconds = 0.0;
	/** 남은 소리가 없는 것을 처음 본 시각. 0이면 아직 남았다. */
	double EmptySeconds = 0.0;
	/** 아직 서버에 보내지 않은 토막. */
	TArray<FString> PartsLeft;
	/** 토막 하나를 서버가 만들거나 뒤 스레드가 다듬는 중. */
	bool bPreparing = false;
	/** 다 말한 뒤에 남길 결과. */
	const TCHAR* EndResult = nullptr;
	FHttpRequestPtr HttpRequest;
	/** 지금 대답의 측정 값. SpeechId는 말할 때마다 하나씩 커진다. */
	AgentWingman::Metrics::FSpeechEntry Current;

	UPROPERTY(Transient)
	TObjectPtr<UAudioComponent> Audio;

	UPROPERTY(Transient)
	TObjectPtr<UAIAgentSpeechSound> Sound;
};
