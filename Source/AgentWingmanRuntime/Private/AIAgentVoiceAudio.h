// 음성 입력(M3.13)과 대답(M3.14)의 소리 처리. 월드에 기대지 않는 순수 함수만 둔다(AgentWingman.Voice.* 테스트).
// 녹음은 메모리에만 두고 디스크에 쓰지 않는다.

#pragma once

#include "CoreMinimal.h"

namespace AgentWingman::Voice
{
	/** 인식기가 받는 샘플레이트. */
	inline constexpr int32 TargetSampleRate = 16000;

	/** 녹음한 그대로의 소리(채널이 섞여 있음, -1~1). */
	struct FAudio
	{
		TArray<float> Samples;
		int32 NumChannels = 0;
		int32 SampleRate = 0;

		float GetSeconds() const
		{
			return NumChannels > 0 && SampleRate > 0 ? static_cast<float>(Samples.Num() / NumChannels) / SampleRate : 0.f;
		}
	};

	/**
	 * 채널을 합치고 16kHz로 바꾼다. 낮은 샘플레이트로 줄일 때는 먼저 걸러 잡음이 접히지 않게 한다.
	 * 엔진의 Audio::Resample은 에디터에서만 동작해서(AudioResampler.cpp의 WITH_LIBSAMPLERATE) 직접 계산한다.
	 */
	TArray<float> ToMono16k(const FAudio& Audio);

	/**
	 * 피치(80~400Hz)가 있는 소리의 길이(ms). 말의 모음은 길게 나오고 총소리·잡음은 거의 나오지 않는다.
	 * EnoughMs에 닿으면 그만 센다(0이면 끝까지).
	 * @param OutSpanMs 그런 소리가 처음 나온 때부터 마지막까지의 시간. 말한 길이로 쓴다. EnoughMs가 0일 때만 뜻이 있다.
	 */
	int32 MeasureVoicedMs(TConstArrayView<float> Mono16k, int32 EnoughMs = 0, int32* OutSpanMs = nullptr);

	/** 16kHz 모노 16비트 PCM WAV. */
	TArray<uint8> MakeWav(TConstArrayView<float> Mono16k);

	/** 16비트 PCM WAV를 읽는다(합성 서버의 답, 시험용 입력). */
	bool ReadWav(TConstArrayView<uint8> Bytes, FAudio& OutAudio);

	/**
	 * 합성한 말을 재생할 소리로 다듬는다: 채널을 합치고, 앞뒤 무음을 자르고(합성기가 앞에 0.3초쯤 넣는다), 문장마다 다른 크기를 맞춘다.
	 * 소리가 없거나 재생할 수 없는 형식이면 빈 배열.
	 */
	TArray<int16> MakeSpeechSamples(const FAudio& Audio);
}
