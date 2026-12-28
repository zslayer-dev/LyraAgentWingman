// M3.13 자동화 테스트: AgentWingman.Voice.* (소리 변환, 말소리 검사, 들은 글 거르기). 마이크와 인식 서버는 쓰지 않는다.

#include "AIAgentHttpProvider.h"
#include "AIAgentMetrics.h"
#include "AIAgentSettings.h"
#include "AIAgentVoiceAudio.h"
#include "AIAgentVoiceText.h"
#include "Math/RandomStream.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace AgentWingman::VoiceTests
{
	using namespace AgentWingman::Voice;

	/** Frequency의 사인파. 두 번째 채널은 비운다. */
	FAudio MakeTone(double Frequency, double Seconds, int32 SampleRate, int32 NumChannels)
	{
		FAudio Audio;
		Audio.NumChannels = NumChannels;
		Audio.SampleRate = SampleRate;
		const int32 NumFrames = FMath::RoundToInt32(Seconds * SampleRate);
		for (int32 Frame = 0; Frame < NumFrames; ++Frame)
		{
			const float Value = static_cast<float>(0.5 * FMath::Sin(UE_DOUBLE_TWO_PI * Frequency * Frame / SampleRate));
			for (int32 Channel = 0; Channel < NumChannels; ++Channel)
			{
				Audio.Samples.Add(Channel == 0 ? Value : 0.f);
			}
		}
		return Audio;
	}

	double GetRms(TConstArrayView<float> Samples)
	{
		double Sum = 0.0;
		for (const float Sample : Samples)
		{
			Sum += Sample * Sample;
		}
		return Samples.IsEmpty() ? 0.0 : FMath::Sqrt(Sum / Samples.Num());
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentVoiceAudioTest, "AgentWingman.Voice.Audio",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentVoiceAudioTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::VoiceTests;

	for (const int32 SampleRate : { 16000, 44100, 48000 })
	{
		// 스테레오의 한쪽에만 소리가 있으면 합쳐서 절반이 된다: 0.5 / 2 / 루트2.
		const TArray<float> Speech = ToMono16k(MakeTone(300.0, 1.0, SampleRate, 2));
		TestTrue(FString::Printf(TEXT("%d Hz: about 1 second"), SampleRate), FMath::Abs(Speech.Num() - 16000) <= 1);
		TestTrue(FString::Printf(TEXT("%d Hz: 300 Hz is kept"), SampleRate), FMath::IsNearlyEqual(GetRms(Speech), 0.25 / UE_DOUBLE_SQRT_2, 0.005));
	}
	// 새 샘플레이트로 담을 수 없는 높은 소리는 낮은 소리로 접히지 않고 사라져야 한다.
	TestTrue(TEXT("12 kHz is removed"), GetRms(ToMono16k(MakeTone(12000.0, 1.0, 48000, 1))) < 0.005);
	TestTrue(TEXT("no audio"), ToMono16k(FAudio()).IsEmpty());

	const TArray<float> Tone = ToMono16k(MakeTone(300.0, 0.5, 16000, 1));
	const TArray<uint8> Wav = MakeWav(Tone);
	FAudio Read;
	TestEqual(TEXT("wav size"), Wav.Num(), 44 + Tone.Num() * 2);
	TestTrue(TEXT("wav can be read back"), ReadWav(Wav, Read) && Read.NumChannels == 1 && Read.SampleRate == 16000 && Read.Samples.Num() == Tone.Num());
	TestTrue(TEXT("wav keeps the level"), FMath::IsNearlyEqual(GetRms(Read.Samples), GetRms(Tone), 0.001));
	TestFalse(TEXT("not a wav"), ReadWav(TArray<uint8>({ 1, 2, 3 }), Read));

	const double StartSeconds = FPlatformTime::Seconds();
	const TArray<float> Long = ToMono16k(MakeTone(300.0, 10.0, 48000, 2));
	MeasureVoicedMs(Long);
	AddInfo(FString::Printf(TEXT("10s stereo 48 kHz: %.0f ms including the test tone"), (FPlatformTime::Seconds() - StartSeconds) * 1000.0));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentVoiceGateTest, "AgentWingman.Voice.Gate",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentVoiceGateTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::VoiceTests;

	// 따옴표 없이 적으면 ini가 "//" 뒤를 주석으로 잘라 음성이 항상 거절된다.
	TestTrue(TEXT("server address from the plugin ini is this PC"), FAIAgentHttpProvider::IsLocalHostUrl(GetDefault<UAIAgentSettings>()->VoiceServerUrl));

	const int32 MinMs = GetDefault<UAIAgentSettings>()->VoiceMinVoicedMs;
	TestEqual(TEXT("gate from the plugin ini"), MinMs, 100);

	const TArray<float> Voiced = ToMono16k(MakeTone(150.0, 1.0, 48000, 1));
	TestTrue(TEXT("1s of pitched sound"), MeasureVoicedMs(Voiced) > 800);
	int32 SpanMs = 0;
	MeasureVoicedMs(Voiced, 0, &SpanMs);
	TestTrue(FString::Printf(TEXT("span of 1s (%d ms)"), SpanMs), SpanMs > 900 && SpanMs <= 1000);
	TestEqual(TEXT("stops counting when it is enough"), MeasureVoicedMs(Voiced, MinMs), MinMs);
	TestTrue(TEXT("a 60 ms blip is not enough"), MeasureVoicedMs(ToMono16k(MakeTone(150.0, 0.06, 48000, 1))) < MinMs);

	TArray<float> Silence;
	Silence.SetNumZeroed(16000);
	TestEqual(TEXT("silence"), MeasureVoicedMs(Silence), 0);

	FRandomStream Random(1);
	TArray<float> Noise;
	for (int32 Index = 0; Index < 32000; ++Index)
	{
		Noise.Add(Random.FRandRange(-0.5f, 0.5f));
	}
	TestTrue(TEXT("noise"), MeasureVoicedMs(Noise) < MinMs);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentVoiceTextTest, "AgentWingman.Voice.Text",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentVoiceTextTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::VoiceTests;

	const TArray<FString>& Words = GetDefault<UAIAgentSettings>()->VoiceCommandWords;
	TestTrue(TEXT("command words from the plugin ini"), Words.Num() > 20);

	struct FCase
	{
		const TCHAR* Raw;
		const TCHAR* Text;
		const TCHAR* Reject;
		const TCHAR* Note;
	};
	const TCHAR* const None = TEXT("");
	const TCHAR* const FourToOne = TEXT("4번을 1번으로 고침");
	const FCase Cases[] = {
		// 보낸다
		{ TEXT(" 2번 거점으로 가.\n"), TEXT("2번 거점으로 가"), None, None },
		{ TEXT("이번 거점으로 가."), TEXT("2번 거점으로 가"), None, None },
		{ TEXT("따라와."), TEXT("따라와"), None, None },
		{ TEXT("나한테 와"), TEXT("나한테 와"), None, None },
		{ TEXT("적한테 수류탄 던지고, 1번 거점으로 가서 지켜."), TEXT("적한테 수류탄 던지고 1번 거점으로 가서 지켜"), None, None },
		// 없는 거점: 4번만 고친다
		{ TEXT("4번 거점으로 가."), TEXT("1번 거점으로 가"), None, FourToOne },
		{ TEXT("4번 거점으로 가서 지켜."), TEXT("1번 거점으로 가서 지켜"), None, FourToOne },
		{ TEXT("5번 거점으로 가."), TEXT("5번 거점으로 가"), TEXT("UnknownPoint:5"), None },
		{ TEXT("14번 거점으로 가."), TEXT("14번 거점으로 가"), TEXT("UnknownPoint:14"), None },
		{ TEXT("4번 거점으로 갔다가 5번 거점으로 가"), TEXT("4번 거점으로 갔다가 5번 거점으로 가"), TEXT("UnknownPoint:5"), None },
		// 짧은 규칙 명령과 자음·모음 하나만 다르면 고친다(2026-12-28 PIE에서 나온 글)
		{ TEXT("따라봐."), TEXT("따라와"), None, TEXT("'따라봐'에서 고침") },
		{ TEXT("따로와."), TEXT("따라와"), None, TEXT("'따로와'에서 고침") },
		{ TEXT("이루와."), TEXT("이리 와"), None, TEXT("'이루와'에서 고침") },
		{ TEXT("멈처."), TEXT("멈춰"), None, TEXT("'멈처'에서 고침") },
		{ TEXT("더라와."), TEXT("따라와"), None, TEXT("'더라와'에서 고침") },
		// 둘 이상 다르면 고치지 않는다
		{ TEXT("던져."), TEXT("던져"), None, None },
		{ TEXT("돌아와."), TEXT("돌아와"), None, None },
		{ TEXT("따라가."), TEXT("따라가"), None, None },
		{ TEXT("저기 지켜."), TEXT("저기 지켜"), None, None },
		{ TEXT("따라와 1"), TEXT("따라와 1"), None, None },
		// 지어낸 글
		{ TEXT(""), TEXT(""), TEXT("Empty"), None },
		{ TEXT(" . "), TEXT(""), TEXT("Empty"), None },
		{ TEXT("-너한테 돌아와.\n-너한테 돌아와."), TEXT("너한테 돌아와 너한테 돌아와"), TEXT("Invented"), None },
		{ TEXT("따라와. 따라와."), TEXT("따라와 따라와"), TEXT("Invented"), None },
		{ TEXT("[음악]"), TEXT("음악"), TEXT("Invented"), None },
		{ TEXT("(총소리) 멈춰"), TEXT("총소리 멈춰"), TEXT("Invented"), None },
		// 명령 낱말 없음. 한 글자 낱말은 어절 전체와 비교하므로 "가끔", "와인"은 해당하지 않는다.
		{ TEXT("감사합니다."), TEXT("감사합니다"), TEXT("NotCommand"), None },
		{ TEXT("가끔 와인을 마셔"), TEXT("가끔 와인을 마셔"), TEXT("NotCommand"), None },
		// "이번에"는 숫자로 바꾸지 않는다.
		{ TEXT("이번에 거점으로 가"), TEXT("이번에 거점으로 가"), None, None },
	};
	for (const FCase& Case : Cases)
	{
		const FHeard Heard = Interpret(Case.Raw, 3, Words);
		TestEqual(FString::Printf(TEXT("text of \"%s\""), Case.Raw), Heard.Text, FString(Case.Text));
		TestEqual(FString::Printf(TEXT("reject reason of \"%s\""), Case.Raw), Heard.RejectReason, FString(Case.Reject));
		TestEqual(FString::Printf(TEXT("note of \"%s\""), Case.Raw), Heard.Note, FString(Case.Note));
	}

	TestTrue(TEXT("a point command in 0.4s"), IsTooLongForSpeech(TEXT("2번 거점으로 가"), 400, 85));
	TestFalse(TEXT("a point command in 0.7s"), IsTooLongForSpeech(TEXT("2번 거점으로 가"), 700, 85));
	TestFalse(TEXT("a long command in 1.4s"), IsTooLongForSpeech(TEXT("적한테 수류탄 던지고 2번 거점으로 가서 지켜"), 1400, 85));
	TestFalse(TEXT("a short command"), IsTooLongForSpeech(TEXT("따라와"), 100, 85));
	TestFalse(TEXT("turned off"), IsTooLongForSpeech(TEXT("2번 거점으로 가"), 100, 0));

	// 인식기가 지어내는 자막 문장(플러그인 ini 목록)은 잡담으로도 보내지 않는다.
	const TArray<FString>& Ignored = GetDefault<UAIAgentSettings>()->ChatIgnorePhrases;
	TestTrue(TEXT("subtitle phrase"), HasIgnoredPhrase(TEXT("시청해 주셔서 감사합니다"), Ignored));
	TestTrue(TEXT("spacing is ignored"), HasIgnoredPhrase(TEXT("구독과좋아요 부탁드려요"), Ignored));
	TestFalse(TEXT("small talk"), HasIgnoredPhrase(TEXT("오늘 잘하자 날씨는 어때"), Ignored));
	TestFalse(TEXT("empty phrase matches nothing"), HasIgnoredPhrase(TEXT("안녕"), { FString() }));

	TestEqual(TEXT("point 4 exists"), Interpret(TEXT("4번 거점으로 가"), 4, Words).Text, FString(TEXT("4번 거점으로 가")));
	TestEqual(TEXT("no points on this map"), Interpret(TEXT("4번 거점으로 가"), 0, Words).RejectReason, FString(TEXT("UnknownPoint:4")));

	AgentWingman::Metrics::FVoiceEntry Entry;
	Entry.VoiceId = 7;
	Entry.RequestId = 3;
	Entry.Result = TEXT("Accepted");
	const FString Line = AgentWingman::Metrics::MakeVoiceLine(Entry);
	TestTrue(TEXT("metrics line"), Line.Contains(TEXT("\"event\":\"voice\"")) && Line.Contains(TEXT("\"requestId\":3")) && !Line.Contains(TEXT("\n")));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
