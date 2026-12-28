#include "AIAgentVoiceAudio.h"

namespace AgentWingman::Voice
{
	TArray<float> ToMono16k(const FAudio& Audio)
	{
		TArray<float> Mono;
		if (Audio.NumChannels <= 0 || Audio.SampleRate <= 0)
		{
			return Mono;
		}
		const int32 NumFrames = Audio.Samples.Num() / Audio.NumChannels;
		Mono.SetNumUninitialized(NumFrames);
		for (int32 Frame = 0; Frame < NumFrames; ++Frame)
		{
			float Sum = 0.f;
			for (int32 Channel = 0; Channel < Audio.NumChannels; ++Channel)
			{
				Sum += Audio.Samples[Frame * Audio.NumChannels + Channel];
			}
			Mono[Frame] = Sum / Audio.NumChannels;
		}
		if (Audio.SampleRate == TargetSampleRate)
		{
			return Mono;
		}

		// 창을 씌운 sinc. 줄일 때는 차단 주파수를 새 샘플레이트의 절반보다 조금 낮게 둔다.
		constexpr int32 HalfWidth = 16;
		const double Step = static_cast<double>(Audio.SampleRate) / TargetSampleRate;
		const double Cutoff = 0.95 * FMath::Min(1.0, 1.0 / Step);
		const double Radius = HalfWidth / Cutoff;
		// 소리마다 삼각함수를 부르지 않게 필터 값을 미리 만들어 두고 사이는 직선으로 잇는다.
		constexpr int32 TableSize = 4096;
		TArray<float> Kernel;
		Kernel.SetNumUninitialized(TableSize + 2);
		for (int32 Index = 0; Index < Kernel.Num(); ++Index)
		{
			const double Ratio = FMath::Min(1.0, static_cast<double>(Index) / TableSize);
			const double Angle = UE_DOUBLE_PI * Ratio * HalfWidth;
			Kernel[Index] = static_cast<float>((Index == 0 ? 1.0 : FMath::Sin(Angle) / Angle) * (0.5 + 0.5 * FMath::Cos(UE_DOUBLE_PI * Ratio)));
		}

		TArray<float> Out;
		Out.SetNumUninitialized(FMath::FloorToInt32(NumFrames / Step));
		for (int32 Index = 0; Index < Out.Num(); ++Index)
		{
			const double Center = Index * Step;
			const int32 First = FMath::Max(0, FMath::CeilToInt32(Center - Radius));
			const int32 Last = FMath::Min(NumFrames - 1, FMath::FloorToInt32(Center + Radius));
			float Sum = 0.f;
			float WeightSum = 0.f;
			for (int32 Frame = First; Frame <= Last; ++Frame)
			{
				const float Position = static_cast<float>(FMath::Abs(Frame - Center) / Radius * TableSize);
				const int32 Entry = FMath::Min(static_cast<int32>(Position), TableSize);
				const float Weight = Kernel[Entry] + (Kernel[Entry + 1] - Kernel[Entry]) * (Position - Entry);
				Sum += Weight * Mono[Frame];
				WeightSum += Weight;
			}
			Out[Index] = WeightSum > UE_SMALL_NUMBER ? Sum / WeightSum : 0.f;
		}
		return Out;
	}

	int32 MeasureVoicedMs(TConstArrayView<float> Mono16k, int32 EnoughMs, int32* OutSpanMs)
	{
		// 값은 M3.12 녹음(말 49개, 총소리 69조각)으로 정했다: 8kHz, 40ms 틀, 20ms 간격, 자기상관 0.8 초과.
		constexpr int32 FrameLength = 320;
		constexpr int32 Hop = 160;
		constexpr int32 HopMs = 20;
		constexpr int32 MinLag = 20;
		constexpr int32 MaxLag = 100;
		constexpr float MinRms = 0.003f;
		constexpr float MinCorrelation = 0.8f;

		TArray<float> Half;
		Half.SetNumUninitialized(Mono16k.Num() / 2);
		for (int32 Index = 0; Index < Half.Num(); ++Index)
		{
			Half[Index] = 0.5f * (Mono16k[2 * Index] + Mono16k[2 * Index + 1]);
		}

		int32 VoicedMs = 0;
		int32 FirstStart = INDEX_NONE;
		int32 LastStart = 0;
		float Frame[FrameLength];
		for (int32 Start = 0; Start + FrameLength <= Half.Num(); Start += Hop)
		{
			float Mean = 0.f;
			for (int32 Index = 0; Index < FrameLength; ++Index)
			{
				Mean += Half[Start + Index];
			}
			Mean /= FrameLength;
			float Energy = 0.f;
			for (int32 Index = 0; Index < FrameLength; ++Index)
			{
				Frame[Index] = Half[Start + Index] - Mean;
				Energy += Frame[Index] * Frame[Index];
			}
			if (Energy <= MinRms * MinRms * FrameLength)
			{
				continue;
			}
			for (int32 Lag = MinLag; Lag <= MaxLag; Lag += 2)
			{
				float Product = 0.f;
				float EnergyA = 0.f;
				float EnergyB = 0.f;
				for (int32 Index = 0; Index + Lag < FrameLength; ++Index)
				{
					Product += Frame[Index] * Frame[Index + Lag];
					EnergyA += Frame[Index] * Frame[Index];
					EnergyB += Frame[Index + Lag] * Frame[Index + Lag];
				}
				if (Product > MinCorrelation * FMath::Sqrt(EnergyA * EnergyB) && Product > 0.f)
				{
					VoicedMs += HopMs;
					FirstStart = FirstStart == INDEX_NONE ? Start : FirstStart;
					LastStart = Start;
					break;
				}
			}
			if (EnoughMs > 0 && VoicedMs >= EnoughMs)
			{
				break;
			}
		}
		if (OutSpanMs)
		{
			*OutSpanMs = FirstStart == INDEX_NONE ? 0 : (LastStart - FirstStart + FrameLength) * 1000 / 8000;
		}
		return VoicedMs;
	}

	static void AppendLittleEndian(TArray<uint8>& Out, uint32 Value, int32 NumBytes)
	{
		for (int32 Index = 0; Index < NumBytes; ++Index)
		{
			Out.Add(static_cast<uint8>(Value >> (8 * Index)));
		}
	}

	static uint32 ReadLittleEndian(TConstArrayView<uint8> Bytes, int32 Offset, int32 NumBytes)
	{
		uint32 Value = 0;
		for (int32 Index = 0; Index < NumBytes; ++Index)
		{
			Value |= static_cast<uint32>(Bytes[Offset + Index]) << (8 * Index);
		}
		return Value;
	}

	static void AppendTag(TArray<uint8>& Out, const char* Tag)
	{
		Out.Append(reinterpret_cast<const uint8*>(Tag), 4);
	}

	TArray<uint8> MakeWav(TConstArrayView<float> Mono16k)
	{
		const uint32 DataBytes = Mono16k.Num() * 2;
		TArray<uint8> Out;
		Out.Reserve(44 + DataBytes);
		AppendTag(Out, "RIFF");
		AppendLittleEndian(Out, 36 + DataBytes, 4);
		AppendTag(Out, "WAVE");
		AppendTag(Out, "fmt ");
		AppendLittleEndian(Out, 16, 4);
		AppendLittleEndian(Out, 1, 2);					// PCM
		AppendLittleEndian(Out, 1, 2);					// 모노
		AppendLittleEndian(Out, TargetSampleRate, 4);
		AppendLittleEndian(Out, TargetSampleRate * 2, 4);
		AppendLittleEndian(Out, 2, 2);
		AppendLittleEndian(Out, 16, 2);
		AppendTag(Out, "data");
		AppendLittleEndian(Out, DataBytes, 4);
		for (const float Sample : Mono16k)
		{
			const int32 Value = FMath::RoundToInt32(FMath::Clamp(Sample, -1.f, 1.f) * 32767.f);
			AppendLittleEndian(Out, static_cast<uint32>(Value), 2);
		}
		return Out;
	}

	bool ReadWav(TConstArrayView<uint8> Bytes, FAudio& OutAudio)
	{
		OutAudio = FAudio();
		if (Bytes.Num() < 12 || FMemory::Memcmp(Bytes.GetData(), "RIFF", 4) != 0 || FMemory::Memcmp(Bytes.GetData() + 8, "WAVE", 4) != 0)
		{
			return false;
		}
		bool bPcm16 = false;
		for (int64 Offset = 12; Offset + 8 <= Bytes.Num();)
		{
			const uint8* const Tag = Bytes.GetData() + Offset;
			const int64 Size = ReadLittleEndian(Bytes, static_cast<int32>(Offset) + 4, 4);
			const int32 Body = static_cast<int32>(Offset) + 8;
			const int64 Available = FMath::Min<int64>(Size, Bytes.Num() - Body);
			if (FMemory::Memcmp(Tag, "fmt ", 4) == 0 && Available >= 16)
			{
				OutAudio.NumChannels = ReadLittleEndian(Bytes, Body + 2, 2);
				OutAudio.SampleRate = ReadLittleEndian(Bytes, Body + 4, 4);
				// 1은 PCM, 0xFFFE는 확장 표기(실제 형식은 뒤에 있다).
				const uint32 Format = ReadLittleEndian(Bytes, Body, 2);
				bPcm16 = (Format == 1 || Format == 0xFFFE) && ReadLittleEndian(Bytes, Body + 14, 2) == 16;
			}
			else if (FMemory::Memcmp(Tag, "data", 4) == 0)
			{
				if (!bPcm16 || OutAudio.NumChannels <= 0 || OutAudio.SampleRate <= 0)
				{
					return false;
				}
				OutAudio.Samples.SetNumUninitialized(static_cast<int32>(Available / 2));
				for (int32 Index = 0; Index < OutAudio.Samples.Num(); ++Index)
				{
					OutAudio.Samples[Index] = static_cast<int16>(ReadLittleEndian(Bytes, Body + 2 * Index, 2)) / 32768.f;
				}
				return true;
			}
			Offset = Body + Size + (Size & 1);
		}
		return false;
	}

	TArray<int16> MakeSpeechSamples(const FAudio& Audio)
	{
		constexpr float TargetRms = 0.16f;
		constexpr float Drive = 1.1f;

		TArray<int16> Out;
		if (Audio.NumChannels <= 0 || Audio.SampleRate < 8000 || Audio.SampleRate > 48000)
		{
			return Out;
		}
		TArray<float> Mono;
		Mono.SetNumUninitialized(Audio.Samples.Num() / Audio.NumChannels);
		float Peak = 0.f;
		for (int32 Frame = 0; Frame < Mono.Num(); ++Frame)
		{
			float Sum = 0.f;
			for (int32 Channel = 0; Channel < Audio.NumChannels; ++Channel)
			{
				Sum += Audio.Samples[Frame * Audio.NumChannels + Channel];
			}
			Mono[Frame] = Sum / Audio.NumChannels;
			Peak = FMath::Max(Peak, FMath::Abs(Mono[Frame]));
		}

		const float Quiet = 0.01f * Peak + 0.0015f;
		int32 First = 0;
		int32 Last = Mono.Num() - 1;
		while (First <= Last && FMath::Abs(Mono[First]) <= Quiet)
		{
			++First;
		}
		while (Last >= First && FMath::Abs(Mono[Last]) <= Quiet)
		{
			--Last;
		}
		if (First > Last)
		{
			return Out;
		}
		// 첫소리와 끝소리가 잘리지 않게 조금 남긴다.
		First = FMath::Max(0, First - Audio.SampleRate / 50);
		Last = FMath::Min(Mono.Num() - 1, Last + Audio.SampleRate * 12 / 100);

		double Energy = 0.0;
		int32 NumLoud = 0;
		for (int32 Frame = First; Frame <= Last; ++Frame)
		{
			if (FMath::Abs(Mono[Frame]) > 0.02f * Peak)
			{
				Energy += FMath::Square(static_cast<double>(Mono[Frame]));
				++NumLoud;
			}
		}
		const float Gain = TargetRms / static_cast<float>(FMath::Sqrt(Energy / NumLoud));
		Out.SetNumUninitialized(Last - First + 1);
		for (int32 Index = 0; Index < Out.Num(); ++Index)
		{
			// tanh가 튀는 곳을 눌러 깨지지 않게 한다.
			Out[Index] = static_cast<int16>(FMath::RoundToInt32(FMath::Tanh(Mono[First + Index] * Gain * Drive) / Drive * 32767.f));
		}
		return Out;
	}
}
