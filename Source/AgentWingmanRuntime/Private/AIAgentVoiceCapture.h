// 음성 입력의 소리 원천(M3.13): 실제 마이크와 시험용 WAV 파일.
// 게임 스레드에서만 부른다. 마이크 콜백은 엔진의 녹음 스레드에서 오므로 버퍼를 잠근다.

#pragma once

#include "AIAgentVoiceAudio.h"
#include "Templates/UniquePtr.h"

class IAIAgentVoiceSource
{
public:
	virtual ~IAIAgentVoiceSource() = default;

	/** 녹음을 시작한다. 실패하면 false. */
	virtual bool Start() = 0;
	/** 녹음을 끝내고 소리를 넘겨준다. 돌아온 뒤에는 콜백이 오지 않는다. */
	virtual AgentWingman::Voice::FAudio Stop() = 0;
	/** 첫 소리가 들어온 시각(FPlatformTime::Seconds). 아직이면 0. */
	virtual double GetFirstAudioSeconds() const = 0;
};

namespace AgentWingman::Voice
{
	/** 기본 마이크. MaxSeconds까지만 모은다. */
	TUniquePtr<IAIAgentVoiceSource> MakeMicrophoneSource(float MaxSeconds);

	/** 시험용: 녹음을 끝낼 때 WAV 파일 전체를 내준다. 파일이 없거나 형식이 다르면 Start가 실패한다. */
	TUniquePtr<IAIAgentVoiceSource> MakeFileSource(const FString& Path);
}
