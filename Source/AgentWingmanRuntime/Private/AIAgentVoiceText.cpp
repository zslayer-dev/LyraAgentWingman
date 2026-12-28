#include "AIAgentVoiceText.h"

#include "AIAgentPlanTypes.h"
#include "AIAgentRules.h"
#include "Internationalization/Regex.h"

namespace AgentWingman::Voice
{
	/** 맞은 부분의 그룹 1을 Replace가 준 글로 바꾼다. */
	static FString ReplaceGroup1(const FString& Text, const TCHAR* Pattern, TFunctionRef<FString(const FString&)> Replace)
	{
		FString Out;
		int32 Copied = 0;
		FRegexMatcher Matcher(FRegexPattern(Pattern), Text);
		while (Matcher.FindNext())
		{
			const int32 Begin = Matcher.GetCaptureGroupBeginning(1);
			Out += Text.Mid(Copied, Begin - Copied) + Replace(Matcher.GetCaptureGroup(1));
			Copied = Matcher.GetCaptureGroupEnding(1);
		}
		return Out + Text.Mid(Copied);
	}

	static TArray<FString> SplitWords(const FString& Text)
	{
		TArray<FString> Words;
		Text.ParseIntoArrayWS(Words);
		return Words;
	}

	FString Polish(const FString& Raw)
	{
		FString Text = Raw;
		for (TCHAR& Char : Text)
		{
			if (FChar::IsPunct(Char))
			{
				Char = TEXT(' ');
			}
		}
		Text = FString::Join(SplitWords(Text), TEXT(" "));
		return ReplaceGroup1(Text, TEXT("(?<![가-힣])(일|이|삼) ?번(?= ?거점)"), [](const FString& Number)
		{
			return Number == TEXT("일") ? FString(TEXT("1")) : Number == TEXT("이") ? FString(TEXT("2")) : FString(TEXT("3"));
		});
	}

	bool LooksInvented(const FString& Raw)
	{
		const FString Text = Raw.TrimStartAndEnd();
		int32 Unused = 0;
		if (Text.StartsWith(TEXT("-")))
		{
			return true;
		}
		for (const TCHAR Char : FString(TEXT("[](){}<>*♪♬")))
		{
			if (Text.FindChar(Char, Unused))
			{
				return true;
			}
		}

		TArray<FString> Sentences;
		const TCHAR* const Ends[] = { TEXT("."), TEXT("!"), TEXT("?"), TEXT("\n") };
		Text.ParseIntoArray(Sentences, Ends, UE_ARRAY_COUNT(Ends));
		TSet<FString> Different;
		int32 Count = 0;
		for (const FString& Sentence : Sentences)
		{
			const FString Trimmed = Sentence.TrimStartAndEnd();
			if (!Trimmed.IsEmpty())
			{
				++Count;
				Different.Add(Trimmed);
			}
		}
		return Count > 1 && Different.Num() == 1;
	}

	bool HasCommandWord(const FString& Text, const TArray<FString>& CommandWords)
	{
		for (const FString& Word : SplitWords(Text))
		{
			for (const FString& CommandWord : CommandWords)
			{
				if (CommandWord.Len() > 1 ? Word.StartsWith(CommandWord, ESearchCase::IgnoreCase) : Word == CommandWord)
				{
					return true;
				}
			}
		}
		return false;
	}

	bool HasIgnoredPhrase(const FString& Text, const TArray<FString>& Phrases)
	{
		const FString Joined = Text.Replace(TEXT(" "), TEXT(""));
		return Phrases.ContainsByPredicate([&Joined](const FString& Phrase)
		{
			const FString Wanted = Phrase.Replace(TEXT(" "), TEXT(""));
			return !Wanted.IsEmpty() && Joined.Contains(Wanted);
		});
	}

	bool IsTooLongForSpeech(const FString& Text, int32 SpanMs, int32 MinMsPerSyllable)
	{
		int32 Syllables = 0;
		for (const TCHAR Char : Text)
		{
			Syllables += FChar::IsDigit(Char) || (Char >= 0xAC00 && Char <= 0xD7A3);
		}
		return Syllables >= 6 && SpanMs < FMath::Min(Syllables, 8) * MinMsPerSyllable;
	}

	FHeard Interpret(const FString& Raw, int32 NumControlPoints, const TArray<FString>& CommandWords)
	{
		FHeard Heard;
		Heard.Text = Polish(Raw);
		if (Heard.Text.IsEmpty())
		{
			Heard.RejectReason = TEXT("Empty");
			return Heard;
		}
		if (LooksInvented(Raw))
		{
			Heard.RejectReason = TEXT("Invented");
			return Heard;
		}

		// 맵에 없는 거점 번호. "4번"은 M3.12·M3.13 녹음에서 "1번"을 잘못 들은 것뿐이라 고치고, 나머지는 어느 거점인지 알 수 없어 보내지 않는다.
		const FString Fixed = ReplaceGroup1(Heard.Text, TEXT("([0-9]+) ?번 ?거점"), [&Heard, NumControlPoints](const FString& NumberText)
		{
			const int32 Number = FCString::Atoi(*NumberText);
			if (Number >= 1 && Number <= NumControlPoints)
			{
				return NumberText;
			}
			if (Number == 4 && NumControlPoints >= 1)
			{
				Heard.Note = TEXT("4번을 1번으로 고침");
				return FString(TEXT("1"));
			}
			Heard.RejectReason = TEXT("UnknownPoint:") + NumberText;
			return NumberText;
		});
		if (!Heard.RejectReason.IsEmpty())
		{
			Heard.Note.Reset();
			return Heard;
		}
		Heard.Text = Fixed;

		FAIAgentPlan Unused;
		if (AgentWingman::Rules::TryMatch(Heard.Text, Unused))
		{
			return Heard;
		}
		// 짧은 말은 인식이 흔들린다("따라와" -> "따라봐", "따로와"). 규칙 문장과 자음·모음 하나만 다르면 그 명령으로 본다.
		const FString Similar = AgentWingman::Rules::FindSimilarPhrase(Heard.Text);
		if (!Similar.IsEmpty())
		{
			Heard.Note = FString::Printf(TEXT("'%s'에서 고침"), *Heard.Text);
			Heard.Text = Similar;
			return Heard;
		}
		if (!HasCommandWord(Heard.Text, CommandWords))
		{
			Heard.RejectReason = TEXT("NotCommand");
		}
		return Heard;
	}
}
