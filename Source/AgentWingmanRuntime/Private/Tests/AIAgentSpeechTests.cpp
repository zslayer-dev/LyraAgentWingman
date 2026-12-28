// M3.14 자동화 테스트: AgentWingman.Speech.* (대답을 읽을 글로 바꾸기, 소리 다듬기). 합성 서버와 소리 장치는 쓰지 않는다.

#include "AIAgentMetrics.h"
#include "AIAgentSettings.h"
#include "AIAgentSpeechText.h"
#include "AIAgentVoiceAudio.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

// V3: 대답이 자연스럽게 읽힐 글이 된다.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentSpeechTextTest, "AgentWingman.Speech.Text",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentSpeechTextTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::Speech;

	struct FCase
	{
		const TCHAR* Reply;
		const TCHAR* Spoken;
	};
	const FCase Cases[] = {
		{ TEXT("지금 갈게."), TEXT("지금 갈게.") },
		// 이름과 조사
		{ TEXT("CP_1로 갈게."), TEXT("일번 거점으로 갈게.") },
		{ TEXT("CP_2를 지킬게."), TEXT("이번 거점을 지킬게.") },
		{ TEXT("CP_3 거점으로 갈게."), TEXT("삼번 거점으로 갈게.") },
		{ TEXT("CP_2가 비었어"), TEXT("이번 거점이 비었어") },
		{ TEXT("E1를 공격하고 E2와 싸울게."), TEXT("적을 공격하고 적과 싸울게.") },
		{ TEXT("E1에게 수류탄을 던질게."), TEXT("적에게 수류탄을 던질게.") },
		{ TEXT("P1을 따라갈게."), TEXT("너를 따라갈게.") },
		{ TEXT("P1이 앞장서면 W1이 갈게. W1은 준비됐어."), TEXT("네가 앞장서면 내가 갈게. 나는 준비됐어.") },
		{ TEXT("P1으로 돌아갈게."), TEXT("너로 돌아갈게.") },
		{ TEXT("Moving to CP_2, then E1."), TEXT("Moving to point 2, then the enemy.") },
		{ TEXT("MP3와 CP_x는 그대로"), TEXT("MP3와 CP x는 그대로") },
		// 숫자
		{ TEXT("1번 거점으로 갈게."), TEXT("일번 거점으로 갈게.") },
		{ TEXT("2 번 거점, 12번, 20번"), TEXT("이번 거점, 십이번, 이십번") },
		{ TEXT("10초 동안 지킬게."), TEXT("10초 동안 지킬게.") },
		{ TEXT("On my way."), TEXT("On my way.") },
		// 기호와 줄바꿈
		{ TEXT("**알겠어!**\n“바로” 갈게… 😀"), TEXT("알겠어! 바로 갈게") },
		{ TEXT("..."), TEXT("") },
		{ TEXT("  "), TEXT("") },
	};
	for (const FCase& Case : Cases)
	{
		TestEqual(FString::Printf(TEXT("spoken text of \"%s\""), Case.Reply), MakeSpokenText(Case.Reply, true), FString(Case.Spoken));
	}

	for (const TCHAR* Foreign : { TEXT("알겠어, 去 1번 거점"), TEXT("わかった"), TEXT("Хорошо, 갈게") })
	{
		TestEqual(FString::Printf(TEXT("\"%s\" while acting"), Foreign), MakeSpokenText(Foreign, true), FString(TEXT("알겠어.")));
		TestEqual(FString::Printf(TEXT("\"%s\" as a plain answer"), Foreign), MakeSpokenText(Foreign, false), FString());
	}

	FString Long;
	for (int32 Index = 0; Index < 8; ++Index)
	{
		Long += TEXT("거점을 지키면서 기다릴게. ");
	}
	const FString Short = MakeSpokenText(Long, true);
	TestTrue(TEXT("long text ends at a sentence: ") + Short, Short.Len() <= MaxSpokenLength && Short.Len() > MaxSpokenLength / 2 && Short.EndsWith(TEXT("기다릴게.")));
	const FString Words = MakeSpokenText(FString(TEXT("거점 ")) + FString(Long).Replace(TEXT("."), TEXT("")), true);
	TestTrue(TEXT("no sentence end: cut at a space: ") + Words, Words.Len() <= MaxSpokenLength && Words.Len() > MaxSpokenLength / 2 && Long.Replace(TEXT("."), TEXT("")).Contains(Words.Right(4)));
	TestEqual(TEXT("no spaces"), MakeSpokenText(FString::ChrN(200, TEXT('가')), true).Len(), MaxSpokenLength);

	auto Split = [](const TCHAR* Text) { return FString::Join(SplitForSpeech(Text), TEXT("|")); };
	TestEqual(TEXT("short text is one part"), Split(TEXT("이번 거점으로 갈게.")), FString(TEXT("이번 거점으로 갈게.")));
	TestEqual(TEXT("parts"), Split(TEXT("알겠어, 적한테 수류탄 던지고 이번 거점으로 가서 지키고 있을 테니까 조심해.")), FString(TEXT("알겠어, 적한테 수류탄 던지고|이번 거점으로 가서 지키고 있을 테니까 조심해.")));
	TestEqual(TEXT("sentences"), Split(TEXT("그건 안 되겠어. 누구한테, 어디로인지 모르겠어. 다시 말해 줘.")), FString(TEXT("그건 안 되겠어. 누구한테,|어디로인지 모르겠어. 다시 말해 줘.")));
	TestEqual(TEXT("no place to split"), Split(TEXT("아주 긴 말인데도 쉴 곳이 하나도 없는 문장이 이어집니다")), FString(TEXT("아주 긴 말인데도 쉴 곳이 하나도 없는 문장이 이어집니다")));

	TestEqual(TEXT("korean"), GetLanguage(TEXT("CP 갈게")), FString(TEXT("ko")));
	TestEqual(TEXT("english"), GetLanguage(TEXT("On my way.")), FString(TEXT("en")));

	const FCase Problems[] = {
		{ TEXT("OutOfRange(2500>2000)"), TEXT("그건 안 되겠어. 너무 멀어.") },
		{ TEXT("Failed:Unreachable"), TEXT("그건 안 되겠어. 갈 수 없는 곳이야.") },
		{ TEXT("Failed:NoController"), TEXT("그건 안 되겠어. 길을 못 찾겠어.") },
		{ TEXT("UnknownTarget: steps[0] E9"), TEXT("그건 안 되겠어. 누구한테, 어디로인지 모르겠어.") },
		{ TEXT("MissingApiKey"), TEXT("그건 안 되겠어.") },
		{ TEXT("SomethingNew"), TEXT("그건 안 되겠어.") },
		{ TEXT("Superseded"), TEXT("") },
		{ TEXT("WingmanDead"), TEXT("") },
		{ TEXT("NoWingman"), TEXT("") },
	};
	for (const FCase& Case : Problems)
	{
		TestEqual(FString::Printf(TEXT("problem %s"), Case.Reply), MakeSpokenProblem(Case.Reply), FString(Case.Spoken));
	}

	AgentWingman::Metrics::FSpeechEntry Entry;
	Entry.RequestId = 3;
	Entry.FirstSoundMs = 12.0;
	const FString Line = AgentWingman::Metrics::MakeSpeechLine(Entry);
	TestTrue(TEXT("metrics line"), Line.Contains(TEXT("\"event\":\"speech\"")) && Line.Contains(TEXT("\"requestId\":3")) && Line.Contains(TEXT("\"firstSoundMs\":12")) && !Line.Contains(TEXT("\n")));
	TestFalse(TEXT("sound class setting is read"), GetDefault<UAIAgentSettings>()->ReplyVoiceSoundClass.IsNull());
	TestEqual(TEXT("server address is read"), GetDefault<UAIAgentSettings>()->ReplyVoiceServerUrl, FString(TEXT("http://127.0.0.1:8179")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAIAgentSpeechSamplesTest, "AgentWingman.Speech.Samples",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FAIAgentSpeechSamplesTest::RunTest(const FString& Parameters)
{
	using namespace AgentWingman::Voice;

	auto MakeTone = [](float Level, int32 NumChannels)
	{
		// 0.5초 무음 + 1초 소리 + 0.5초 무음
		FAudio Audio;
		Audio.NumChannels = NumChannels;
		Audio.SampleRate = 24000;
		for (int32 Frame = 0; Frame < 48000; ++Frame)
		{
			const bool bSound = Frame >= 12000 && Frame < 36000;
			for (int32 Channel = 0; Channel < NumChannels; ++Channel)
			{
				Audio.Samples.Add(bSound ? Level * static_cast<float>(FMath::Sin(UE_DOUBLE_TWO_PI * 200.0 * Frame / 24000.0)) : 0.f);
			}
		}
		return Audio;
	};
	auto GetRms = [](const TArray<int16>& Samples)
	{
		double Sum = 0.0;
		for (const int16 Sample : Samples)
		{
			Sum += FMath::Square(Sample / 32768.0);
		}
		return Samples.IsEmpty() ? 0.0 : FMath::Sqrt(Sum / Samples.Num());
	};

	const TArray<int16> Loud = MakeSpeechSamples(MakeTone(0.9f, 1));
	const TArray<int16> Quiet = MakeSpeechSamples(MakeTone(0.09f, 2));
	// 앞 20ms와 뒤 120ms를 남긴다.
	TestTrue(FString::Printf(TEXT("silence is cut (%d samples)"), Loud.Num()), FMath::Abs(Loud.Num() - 24000 * 114 / 100) < 100);
	TestTrue(FString::Printf(TEXT("same loudness (%.3f, %.3f)"), GetRms(Loud), GetRms(Quiet)), FMath::IsNearlyEqual(GetRms(Loud), GetRms(Quiet), 0.005) && GetRms(Loud) > 0.12);
	TestTrue(TEXT("silence only"), MakeSpeechSamples(MakeTone(0.f, 1)).IsEmpty());
	TestTrue(TEXT("no audio"), MakeSpeechSamples(FAudio()).IsEmpty());
	FAudio Odd = MakeTone(0.5f, 1);
	Odd.SampleRate = 1000000;
	TestTrue(TEXT("impossible sample rate"), MakeSpeechSamples(Odd).IsEmpty());

	// PCM이 아닌 WAV(형식 3, float)는 읽지 않는다.
	const TArray<uint8> Pcm = MakeWav(TArray<float>({ 0.1f, 0.2f }));
	TArray<uint8> Float = Pcm;
	Float[20] = 3;
	FAudio Read;
	TestTrue(TEXT("PCM is read"), ReadWav(Pcm, Read));
	TestFalse(TEXT("other formats are refused"), ReadWav(Float, Read));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
