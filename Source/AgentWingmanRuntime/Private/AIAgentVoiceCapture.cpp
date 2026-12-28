#include "AIAgentVoiceCapture.h"

#include "AgentWingmanLog.h"
#include "AudioCaptureDeviceInterface.h"
#include "Features/IModularFeatures.h"
#include "HAL/CriticalSection.h"
#include "HAL/PlatformTime.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "Misc/ScopeLock.h"
#include "Modules/ModuleManager.h"

namespace AgentWingman::Voice
{
	class FMicrophoneSource : public IAIAgentVoiceSource
	{
	public:
		explicit FMicrophoneSource(float InMaxSeconds) : MaxSeconds(InMaxSeconds) {}

		virtual ~FMicrophoneSource() override
		{
			CloseStream();
		}

		virtual bool Start() override
		{
			// FAudioCapture::OpenAudioCaptureStream은 export가 없어 밖에서 링크되지 않는다(AudioCaptureCore.h:54).
			// 그래서 엔진이 하는 대로(AudioCaptureInternal.h의 CreateImpl) 등록된 구현에서 스트림을 직접 만든다.
			if (!FApp::CanEverRenderAudio() || !FModuleManager::Get().LoadModule(TEXT("AudioCapture")))
			{
				return false;
			}
			IModularFeatures::Get().LockModularFeatureList();
			const TArray<Audio::IAudioCaptureFactory*> Factories =
				IModularFeatures::Get().GetModularFeatureImplementations<Audio::IAudioCaptureFactory>(Audio::IAudioCaptureFactory::GetModularFeatureName());
			IModularFeatures::Get().UnlockModularFeatureList();
			if (Factories.IsEmpty() || !Factories[0])
			{
				return false;
			}
			Stream = Factories[0]->CreateNewAudioCaptureStream();
			if (!Stream)
			{
				return false;
			}

			Audio::FAudioCaptureDeviceParams Params;
			Audio::FOnAudioCaptureFunction OnCapture = [this](const void* Data, int32 NumFrames, int32 NumChannels, int32 SampleRate, double, bool)
			{
				Append(static_cast<const float*>(Data), NumFrames, NumChannels, SampleRate);
			};
			constexpr uint32 NumFramesDesired = 1024;
			if (!Stream->OpenAudioCaptureStream(Params, MoveTemp(OnCapture), NumFramesDesired) || !Stream->StartStream())
			{
				CloseStream();
				return false;
			}
			return true;
		}

		virtual FAudio Stop() override
		{
			CloseStream();
			FScopeLock Lock(&Mutex);
			return MoveTemp(Captured);
		}

		virtual double GetFirstAudioSeconds() const override
		{
			FScopeLock Lock(&Mutex);
			return FirstAudioSeconds;
		}

	private:
		/** 녹음 스레드에서 온다. */
		void Append(const float* Data, int32 NumFrames, int32 NumChannels, int32 SampleRate)
		{
			if (!Data || NumFrames <= 0 || NumChannels <= 0 || SampleRate <= 0)
			{
				return;
			}
			FScopeLock Lock(&Mutex);
			if (FirstAudioSeconds == 0.0)
			{
				FirstAudioSeconds = FPlatformTime::Seconds();
				Captured.NumChannels = NumChannels;
				Captured.SampleRate = SampleRate;
				Captured.Samples.Reserve(FMath::CeilToInt32(MaxSeconds * SampleRate) * NumChannels);
			}
			const int32 MaxSamples = FMath::CeilToInt32(MaxSeconds * SampleRate) * NumChannels;
			const int32 Count = FMath::Min(NumFrames * NumChannels, MaxSamples - Captured.Samples.Num());
			if (NumChannels == Captured.NumChannels && Count > 0)
			{
				Captured.Samples.Append(Data, Count);
			}
		}

		void CloseStream()
		{
			if (Stream)
			{
				// 녹음 스레드가 끝날 때까지 기다린다(WasapiStreamManager.cpp의 StopStream).
				// 녹음 중이 아닐 때 StopStream을 부르면 엔진의 check에 걸린다.
				if (Stream->IsCapturing())
				{
					Stream->StopStream();
				}
				if (Stream->IsStreamOpen())
				{
					Stream->CloseStream();
				}
				Stream.Reset();
			}
		}

		const float MaxSeconds;
		TUniquePtr<Audio::IAudioCaptureStream> Stream;
		mutable FCriticalSection Mutex;
		FAudio Captured;
		double FirstAudioSeconds = 0.0;
	};

	class FFileSource : public IAIAgentVoiceSource
	{
	public:
		explicit FFileSource(const FString& InPath) : Path(InPath) {}

		virtual bool Start() override
		{
			TArray<uint8> Bytes;
			if (!FFileHelper::LoadFileToArray(Bytes, *Path, FILEREAD_Silent) || !ReadWav(Bytes, Loaded))
			{
				UE_LOG(LogAgentWingman, Warning, TEXT("Voice file not usable (16-bit PCM WAV needed)"));
				return false;
			}
			StartSeconds = FPlatformTime::Seconds();
			return true;
		}
		virtual FAudio Stop() override { return MoveTemp(Loaded); }
		virtual double GetFirstAudioSeconds() const override { return StartSeconds; }

	private:
		FString Path;
		FAudio Loaded;
		double StartSeconds = 0.0;
	};

	TUniquePtr<IAIAgentVoiceSource> MakeMicrophoneSource(float MaxSeconds)
	{
		return MakeUnique<FMicrophoneSource>(MaxSeconds);
	}

	TUniquePtr<IAIAgentVoiceSource> MakeFileSource(const FString& Path)
	{
		return MakeUnique<FFileSource>(Path);
	}
}
