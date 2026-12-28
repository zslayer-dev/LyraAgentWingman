// 메모리에 있는 대답 소리(16비트 모노)를 오디오 렌더 스레드에 넘기는 소리(M3.14). 토막은 QueueAudio로 이어 붙인다.
// 엔진이 언제 가져갔는지 적어, 첫 소리까지의 시간과 멈춘 뒤에도 가져갔는지를 잰다.

#pragma once

#include "Sound/SoundWaveProcedural.h"
#include <atomic>
#include "AIAgentSpeechSound.generated.h"

namespace AgentWingman::Speech
{
	/** 렌더 스레드가 적고 게임 스레드가 읽는다. 시각은 FPlatformTime::Seconds, 0이면 아직 없음. */
	struct FPlayState
	{
		std::atomic<double> FirstSeconds = 0.0;
		std::atomic<double> LastSeconds = 0.0;
	};
}

UCLASS()
class UAIAgentSpeechSound : public USoundWaveProcedural
{
	GENERATED_BODY()

public:
	UAIAgentSpeechSound(const FObjectInitializer& ObjectInitializer);

	virtual int32 GeneratePCMData(uint8* PCMData, const int32 SamplesNeeded) override;

	const TSharedRef<AgentWingman::Speech::FPlayState, ESPMode::ThreadSafe> PlayState;
};
