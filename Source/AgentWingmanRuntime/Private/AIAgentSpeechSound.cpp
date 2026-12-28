#include "AIAgentSpeechSound.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(AIAgentSpeechSound)

UAIAgentSpeechSound::UAIAgentSpeechSound(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
	, PlayState(MakeShared<AgentWingman::Speech::FPlayState, ESPMode::ThreadSafe>())
{
	NumChannels = 1;
	// 끝나는 때는 컴포넌트가 정한다.
	Duration = INDEFINITELY_LOOPING_DURATION;
	// 게임 소리가 0이거나 창이 뒤에 있어도 말은 흘러가서 제때 끝난다.
	VirtualizationMode = EVirtualizationMode::PlayWhenSilent;
	// 조금씩 넘겨야 잰 시각이 실제 재생과 가깝다.
	NumSamplesToGeneratePerCallback = 1024;
}

int32 UAIAgentSpeechSound::GeneratePCMData(uint8* PCMData, const int32 SamplesNeeded)
{
	if (GetAvailableAudioByteCount() > 0)
	{
		const double Now = FPlatformTime::Seconds();
		if (PlayState->FirstSeconds == 0.0)
		{
			PlayState->FirstSeconds = Now;
		}
		PlayState->LastSeconds = Now;
	}
	// 줄 것이 없으면 부모가 무음을 준다. 토막 사이나, 다 말한 뒤 컴포넌트가 멈출 때까지가 그렇다.
	return Super::GeneratePCMData(PCMData, SamplesNeeded);
}
