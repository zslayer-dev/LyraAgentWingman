#include "AIAgentSpeechText.h"

#include "Internationalization/Regex.h"

namespace AgentWingman::Speech
{
	static bool IsHangul(TCHAR Char)
	{
		return Char >= 0xAC00 && Char <= 0xD7A3;
	}

	/** 라틴 문자와 한글이 아닌 문자(키릴, 아랍, 가나, 한자 등). */
	static bool IsForeignLetter(TCHAR Char)
	{
		const bool bJamo = (Char >= 0x1100 && Char <= 0x11FF) || (Char >= 0x3130 && Char <= 0x318F);
		return !bJamo && ((Char >= 0x0370 && Char <= 0x1DFF) || (Char >= 0x2E80 && Char <= 0x2FDF) || (Char >= 0x3040 && Char <= 0xABFF) || (Char >= 0xF900 && Char <= 0xFAFF));
	}

	/** 1~99를 한자어 수로 읽는다. 그 밖은 숫자 그대로 둔다. */
	static FString ReadNumber(const FString& Digits)
	{
		static const TCHAR* const Names[] = { TEXT(""), TEXT("일"), TEXT("이"), TEXT("삼"), TEXT("사"), TEXT("오"), TEXT("육"), TEXT("칠"), TEXT("팔"), TEXT("구") };
		const int32 Number = FCString::Atoi(*Digits);
		if (Digits.Len() > 2 || Number <= 0)
		{
			return Digits;
		}
		const int32 Tens = Number / 10;
		return FString(Tens > 1 ? Names[Tens] : TEXT("")) + (Tens > 0 ? TEXT("십") : TEXT("")) + Names[Number % 10];
	}

	/** 낱말의 마지막 글자에 맞게 조사를 고른다. */
	static FString FixParticle(const FString& Word, const FString& Particle)
	{
		const int32 Final = IsHangul(Word[Word.Len() - 1]) ? (Word[Word.Len() - 1] - 0xAC00) % 28 : 0;
		const bool bFinal = Final != 0;
		if (Particle == TEXT("을") || Particle == TEXT("를")) { return bFinal ? TEXT("을") : TEXT("를"); }
		if (Particle == TEXT("이") || Particle == TEXT("가")) { return bFinal ? TEXT("이") : TEXT("가"); }
		if (Particle == TEXT("은") || Particle == TEXT("는")) { return bFinal ? TEXT("은") : TEXT("는"); }
		if (Particle == TEXT("과") || Particle == TEXT("와")) { return bFinal ? TEXT("과") : TEXT("와"); }
		// ㄹ 받침은 "로"를 쓴다.
		return bFinal && Final != 8 ? TEXT("으로") : TEXT("로");
	}

	/** 컨텍스트의 이름(CP_2, E1, P1, W1)을 말로 바꾼다. */
	static FString ReplaceIds(const FString& Text, bool bKorean)
	{
		FString Out;
		int32 Copied = 0;
		// 그룹 1 거점 번호(뒤의 "거점"은 겹치지 않게 함께 먹는다), 2 그 밖의 이름, 3 조사.
		FRegexMatcher Matcher(FRegexPattern(TEXT("(?<![A-Za-z0-9_])(?:CP[_ ]?(\\d+)(?: ?거점)?|([EPW])\\d+)(?![A-Za-z0-9_])(?:(으로|로|을|를|이|가|은|는|과|와)(?![가-힣]))?")), Text);
		while (Matcher.FindNext())
		{
			const FString Number = Matcher.GetCaptureGroup(1);
			const FString Kind = Matcher.GetCaptureGroup(2);
			const FString Particle = Matcher.GetCaptureGroup(3);
			FString Word;
			if (!Number.IsEmpty())
			{
				Word = bKorean ? ReadNumber(Number) + TEXT("번 거점") : TEXT("point ") + Number;
			}
			else if (Kind == TEXT("E"))
			{
				Word = bKorean ? TEXT("적") : TEXT("the enemy");
			}
			else if (Kind == TEXT("P"))
			{
				Word = bKorean ? TEXT("너") : TEXT("you");
			}
			else
			{
				Word = bKorean ? TEXT("나") : TEXT("me");
			}
			if (!Particle.IsEmpty())
			{
				const FString Fixed = FixParticle(Word, Particle);
				Word = Fixed == TEXT("가") && Word == TEXT("너") ? FString(TEXT("네가")) : Fixed == TEXT("가") && Word == TEXT("나") ? FString(TEXT("내가")) : Word + Fixed;
			}
			Out += Text.Mid(Copied, Matcher.GetMatchBeginning() - Copied) + Word;
			Copied = Matcher.GetMatchEnding();
		}
		return Out + Text.Mid(Copied);
	}

	/** "1번"을 "한 번"으로 읽지 않게 숫자를 한글로 적는다. */
	static FString ReplaceNumbers(const FString& Text)
	{
		FString Out;
		int32 Copied = 0;
		FRegexMatcher Matcher(FRegexPattern(TEXT("(?<![0-9.])(\\d{1,2}) ?번")), Text);
		while (Matcher.FindNext())
		{
			Out += Text.Mid(Copied, Matcher.GetMatchBeginning() - Copied) + ReadNumber(Matcher.GetCaptureGroup(1)) + TEXT("번");
			Copied = Matcher.GetMatchEnding();
		}
		return Out + Text.Mid(Copied);
	}

	FString Shorten(const FString& Text, int32 MaxLength)
	{
		if (Text.Len() <= MaxLength)
		{
			return Text;
		}
		int32 End = MaxLength;
		while (End > 0 && !(FString(TEXT(".!?")).Contains(FString::Chr(Text[End - 1])) && Text[End] == TEXT(' ')))
		{
			--End;
		}
		if (End == 0)
		{
			End = MaxLength;
			while (End > 0 && Text[End] != TEXT(' '))
			{
				--End;
			}
		}
		return Text.Left(End > 0 ? End : MaxLength).TrimEnd();
	}

	TArray<FString> SplitForSpeech(const FString& Text)
	{
		// 토막이 너무 짧으면 그것을 말하는 동안 다음 토막을 만들지 못해 말이 끊긴다.
		constexpr int32 MinLength = 12;
		TArray<FString> Parts;
		int32 Start = 0;
		for (int32 Space = 0; Space < Text.Len(); ++Space)
		{
			if (Text[Space] != TEXT(' ') || Space - Start < MinLength || Text.Len() - Space <= MinLength)
			{
				continue;
			}
			const bool bPunctuation = FString(TEXT(".,!?")).Contains(FString::Chr(Text[Space - 1]));
			// "지키고 있을게"는 한 덩어리로 읽는다.
			const bool bAndThen = Text[Space - 1] == TEXT('고') && Text[Space + 1] != TEXT('있');
			if (bPunctuation || bAndThen)
			{
				Parts.Add(Text.Mid(Start, Space - Start));
				Start = Space + 1;
			}
		}
		Parts.Add(Text.Mid(Start));
		return Parts;
	}

	FString GetLanguage(const FString& Text)
	{
		for (const TCHAR Char : Text)
		{
			if (IsHangul(Char))
			{
				return TEXT("ko");
			}
		}
		return TEXT("en");
	}

	FString MakeSpokenText(const FString& Reply, bool bPlanRuns)
	{
		FString Text;
		for (const TCHAR Char : Reply)
		{
			if (IsForeignLetter(Char))
			{
				return bPlanRuns ? FString(TEXT("알겠어.")) : FString();
			}
			const bool bLatin = (Char >= TEXT('0') && Char <= TEXT('9')) || (Char >= TEXT('A') && Char <= TEXT('Z')) || (Char >= TEXT('a') && Char <= TEXT('z')) || (Char >= 0x00C0 && Char <= 0x024F);
			const bool bPunctuation = FString(TEXT(".,!?'%:-_")).Contains(FString::Chr(Char));
			Text.AppendChar(bLatin || bPunctuation || IsHangul(Char) ? Char : Char == 0x2019 ? TEXT('\'') : TEXT(' '));
		}
		const bool bKorean = GetLanguage(Text) == TEXT("ko");
		Text = ReplaceIds(Text, bKorean);
		if (bKorean)
		{
			Text = ReplaceNumbers(Text);
		}
		Text.ReplaceCharInline(TEXT('_'), TEXT(' '));

		TArray<FString> Words;
		Text.ParseIntoArrayWS(Words);
		Text = Shorten(FString::Join(Words, TEXT(" ")), MaxSpokenLength);
		for (const TCHAR Char : Text)
		{
			if (IsHangul(Char) || FChar::IsAlnum(Char))
			{
				return Text;
			}
		}
		return FString();
	}

	FString MakeSpokenProblem(const FString& Reason)
	{
		// 코드는 AgentWingman::Status::DescribeReason과 같다. 세부까지 적은 것을 먼저 찾는다.
		static const TMap<FString, FString> Texts =
		{
			{ TEXT("Failed:Unreachable"), TEXT("갈 수 없는 곳이야.") },
			{ TEXT("Failed:Blocked"), TEXT("길이 막혔어.") },
			{ TEXT("Failed"), TEXT("길을 못 찾겠어.") },
			{ TEXT("TargetLost"), TEXT("대상이 없어졌어.") },
			{ TEXT("PathBlocked"), TEXT("던질 길이 막혔어.") },
			{ TEXT("OutOfRange"), TEXT("너무 멀어.") },
			{ TEXT("TooClose"), TEXT("너무 가까워.") },
			{ TEXT("Cooldown"), TEXT("수류탄이 아직 준비 안 됐어.") },
			{ TEXT("NoGrenadeAbility"), TEXT("수류탄이 없어.") },
			{ TEXT("ActivateFailed"), TEXT("지금은 던질 수 없어.") },
			{ TEXT("UnknownTarget"), TEXT("누구한테, 어디로인지 모르겠어.") },
			{ TEXT("TargetInvalid"), TEXT("누구한테, 어디로인지 모르겠어.") },
			{ TEXT("UnsupportedStep"), TEXT("할 줄 모르는 일이야.") },
			{ TEXT("ConnectionError"), TEXT("연결이 안 돼.") },
			{ TEXT("TimedOut"), TEXT("생각이 너무 오래 걸렸어.") },
			{ TEXT("HttpStatus"), TEXT("서버에 문제가 있어.") },
			{ TEXT("ParseFailed"), TEXT("잘 이해하지 못했어.") },
			// 화면 글자만으로 충분한 것.
			{ TEXT("Superseded"), FString() },
			{ TEXT("Cancelled"), FString() },
			{ TEXT("WingmanDead"), FString() },
			{ TEXT("WingmanDied"), FString() },
			{ TEXT("NoWingmanPawn"), FString() },
			{ TEXT("NoWingman"), FString() },
			{ TEXT("PawnLost"), FString() },
		};

		const FString* Text = Texts.Find(Reason);
		if (!Text)
		{
			int32 End = 0;
			while (End < Reason.Len() && Reason[End] != TEXT(':') && Reason[End] != TEXT('('))
			{
				++End;
			}
			Text = Texts.Find(Reason.Left(End));
		}
		const FString Refusal = TEXT("그건 안 되겠어.");
		return !Text ? Refusal : Text->IsEmpty() ? FString() : Refusal + TEXT(" ") + *Text;
	}
}
