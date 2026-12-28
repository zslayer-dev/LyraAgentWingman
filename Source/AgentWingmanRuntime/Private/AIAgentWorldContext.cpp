#include "AIAgentWorldContext.h"

#include "AIAgentAbilities.h"
#include "AIAgentRecording.h"
#include "Character/LyraHealthComponent.h"
#include "GameFramework/Actor.h"

namespace AgentWingman::WorldContext
{
	TArray<int32> MakeNameOrder(const TArray<FString>& Names)
	{
		TArray<int32> Order;
		Order.Reserve(Names.Num());
		for (int32 Index = 0; Index < Names.Num(); ++Index)
		{
			Order.Add(Index);
		}
		// 대소문자 구분 비교 + 같은 이름이면 원래 인덱스(안정). 이름은 액터 GetName()이라 PIE마다 같다(PIE 2회로 확인).
		Order.Sort([&Names](int32 A, int32 B)
		{
			const int32 Compare = Names[A].Compare(Names[B], ESearchCase::CaseSensitive);
			return Compare != 0 ? Compare < 0 : A < B;
		});
		return Order;
	}

	TArray<int32> MakeNearestOrder(const TArray<double>& Distances, int32 MaxCount)
	{
		TArray<int32> Order;
		Order.Reserve(Distances.Num());
		for (int32 Index = 0; Index < Distances.Num(); ++Index)
		{
			Order.Add(Index);
		}
		Order.Sort([&Distances](int32 A, int32 B)
		{
			return Distances[A] != Distances[B] ? Distances[A] < Distances[B] : A < B;
		});
		Order.SetNum(FMath::Clamp(MaxCount, 0, Order.Num()));
		return Order;
	}

	FString BuildContextJson(const TArray<FEntry>& Entries)
	{
		// ID·종류는 코드가 만든 ASCII라 이스케이프가 필요 없다. 숫자 형식을 고정하려고 직접 쓴다.
		TArray<FString> Items;
		Items.Reserve(Entries.Num());
		for (const FEntry& Entry : Entries)
		{
			if (Entry.DistanceMeters >= 0.f)
			{
				Items.Add(FString::Printf(TEXT("{\"id\":\"%s\",\"kind\":\"%s\",\"distanceM\":%.1f}"), *Entry.Id, *Entry.Kind, Entry.DistanceMeters));
			}
			else
			{
				Items.Add(FString::Printf(TEXT("{\"id\":\"%s\",\"kind\":\"%s\"}"), *Entry.Id, *Entry.Kind));
			}
		}
		return FString::Printf(TEXT("{\"entities\":[%s]}"), *FString::Join(Items, TEXT(",")));
	}

	FString ComputeContextHash(const TArray<FEntry>& Entries)
	{
		TArray<FString> Keys;
		Keys.Reserve(Entries.Num());
		for (const FEntry& Entry : Entries)
		{
			Keys.Add(Entry.Id + TEXT(":") + Entry.Kind);
		}
		Keys.Sort([](const FString& A, const FString& B) { return A.Compare(B, ESearchCase::CaseSensitive) < 0; });
		return AgentWingman::Recording::HashPrefix12(FString::Join(Keys, TEXT("|")));
	}

	FString DescribeIds(const TArray<FEntry>& Entries)
	{
		TArray<FString> Ids;
		for (const FEntry& Entry : Entries)
		{
			Ids.Add(Entry.Id);
		}
		return FString::Join(Ids, TEXT(" "));
	}

	const FEntry* FindEntry(const TArray<FEntry>& Entries, const FString& Id)
	{
		return Entries.FindByPredicate([&Id](const FEntry& Entry) { return Entry.Id.Equals(Id, ESearchCase::CaseSensitive); });
	}

	bool IsActorUsableTarget(const AActor* Actor)
	{
		if (!IsValid(Actor))
		{
			return false;
		}
		// 거점 볼륨에는 체력 컴포넌트가 없다. 폰이면 사망 시작부터 쓸 수 없다.
		const ULyraHealthComponent* Health = ULyraHealthComponent::FindHealthComponent(Actor);
		return !Health || !Health->IsDeadOrDying();
	}

	bool ValidatePlanTargets(const TArray<FEntry>& Entries, const FAIAgentPlan& Plan, FString& OutReason)
	{
		for (const FAIAgentPlanStep& Step : Plan.Steps)
		{
			if (Step.TargetId.IsEmpty())
			{
				continue;
			}
			const FEntry* Entry = FindEntry(Entries, Step.TargetId);
			if (!Entry)
			{
				OutReason = FString::Printf(TEXT("UnknownTarget:%s"), *Step.TargetId);
				return false;
			}
			const bool bNeedsOtherTarget = Step.Action.Equals(MoveToTargetAction, ESearchCase::CaseSensitive)
				|| Step.Action.Equals(CastAbilityAction, ESearchCase::CaseSensitive);
			if (bNeedsOtherTarget && Entry->Kind == KindWingman)
			{
				OutReason = FString::Printf(TEXT("TargetIsSelf:%s"), *Step.TargetId);
				return false;
			}
			if (!IsActorUsableTarget(Entry->Actor.Get()))
			{
				OutReason = FString::Printf(TEXT("TargetInvalid:%s"), *Step.TargetId);
				return false;
			}
		}
		return true;
	}

	bool IsActionSupported(const FString& Action)
	{
		return Action.Equals(MoveToTargetAction, ESearchCase::CaseSensitive)
			|| Action.Equals(HoldPositionAction, ESearchCase::CaseSensitive)
			|| Action.Equals(CastAbilityAction, ESearchCase::CaseSensitive)
			|| Action.Equals(FollowTargetAction, ESearchCase::CaseSensitive);
	}

	bool ValidatePlanForExecution(const TArray<FEntry>& Entries, const FAIAgentPlan& Plan, FString& OutReason)
	{
		for (int32 Index = 0; Index < Plan.Steps.Num(); ++Index)
		{
			const FAIAgentPlanStep& Step = Plan.Steps[Index];
			if (!IsActionSupported(Step.Action))
			{
				OutReason = FString::Printf(TEXT("UnsupportedStep:%s"), *Step.Action);
				return false;
			}
			if (Step.Action.Equals(CastAbilityAction, ESearchCase::CaseSensitive))
			{
				const AgentWingman::Abilities::FAbilityRule* Rule = AgentWingman::Abilities::FindRule(Step.AbilityId);
				if (!Rule)
				{
					OutReason = FString::Printf(TEXT("AbilityNotAllowed:%s"), *Step.AbilityId);
					return false;
				}
				if (Rule->bRequiresTarget && Step.TargetId.IsEmpty())
				{
					OutReason = FString::Printf(TEXT("AbilityNeedsTarget:%s"), Rule->Id);
					return false;
				}
			}
			const bool bLastStep = Index == Plan.Steps.Num() - 1;
			if (Step.Action.Equals(HoldPositionAction, ESearchCase::CaseSensitive) && !bLastStep && Step.DurationSeconds <= 0.f)
			{
				OutReason = FString::Printf(TEXT("HoldNeedsDuration:steps[%d]"), Index);
				return false;
			}
			if (Step.Action.Equals(FollowTargetAction, ESearchCase::CaseSensitive))
			{
				if (!bLastStep)
				{
					OutReason = FString::Printf(TEXT("FollowNotLast:steps[%d]"), Index);
					return false;
				}
				// 모르는 ID는 아래 ValidatePlanTargets가 UnknownTarget으로 거절한다.
				const FEntry* Entry = FindEntry(Entries, Step.TargetId);
				if (Step.TargetId.IsEmpty() || (Entry && Entry->Kind != KindPlayer))
				{
					OutReason = FString::Printf(TEXT("FollowNeedsPlayer:%s"), *Step.TargetId);
					return false;
				}
			}
		}
		return ValidatePlanTargets(Entries, Plan, OutReason);
	}

	bool MentionsTime(const FString& Text)
	{
		// 한국어·한자는 조사가 붙으므로 글자가 들어 있는지만 본다.
		for (const TCHAR* Part : { TEXT("초"), TEXT("분"), TEXT("시간"), TEXT("동안"), TEXT("잠깐"), TEXT("잠시"), TEXT("秒"), TEXT("分") })
		{
			if (Text.Contains(Part, ESearchCase::CaseSensitive))
			{
				return true;
			}
		}

		// 영어는 낱말 단위로 본다("min"이 "wingman"에 걸리지 않게).
		FString Words = Text.ToLower();
		for (TCHAR& Char : Words)
		{
			const bool bWordChar = (Char >= TEXT('a') && Char <= TEXT('z')) || FChar::IsDigit(Char);
			Char = bWordChar ? Char : TEXT(' ');
		}
		TArray<FString> Tokens;
		Words.ParseIntoArrayWS(Tokens);
		static const TSet<FString> TimeWords = { TEXT("second"), TEXT("seconds"), TEXT("sec"), TEXT("secs"), TEXT("minute"), TEXT("minutes"),
			TEXT("min"), TEXT("mins"), TEXT("hour"), TEXT("hours"), TEXT("moment"), TEXT("while"), TEXT("briefly") };
		for (int32 Index = 0; Index < Tokens.Num(); ++Index)
		{
			const FString& Token = Tokens[Index];
			if (TimeWords.Contains(Token))
			{
				return true;
			}
			if (!FChar::IsDigit(Token[0]))
			{
				continue;
			}
			// "10s", "10sec", "for 10". "10m"은 미터일 수 있어 보지 않는다.
			int32 End = 0;
			while (End < Token.Len() && FChar::IsDigit(Token[End]))
			{
				++End;
			}
			const FString Unit = Token.Mid(End);
			if (Unit == TEXT("s") || TimeWords.Contains(Unit) || (Index > 0 && Tokens[Index - 1] == TEXT("for")))
			{
				return true;
			}
		}
		return false;
	}

	float DropUnspokenHoldDuration(const FString& CommandText, FAIAgentPlan& InOutPlan)
	{
		if (InOutPlan.Steps.IsEmpty())
		{
			return 0.f;
		}
		FAIAgentPlanStep& Last = InOutPlan.Steps.Last();
		if (!Last.Action.Equals(HoldPositionAction, ESearchCase::CaseSensitive) || Last.DurationSeconds <= 0.f || MentionsTime(CommandText))
		{
			return 0.f;
		}

		const float Dropped = Last.DurationSeconds;
		Last.DurationSeconds = 0.f;
		if (MentionsTime(InOutPlan.Reply))
		{
			const bool bKorean = CommandText.GetCharArray().ContainsByPredicate([](TCHAR Char) { return Char >= 0xAC00 && Char <= 0xD7A3; });
			InOutPlan.Reply = bKorean ? TEXT("알겠어, 새 명령이 올 때까지 지킬게.") : TEXT("Got it. I'll hold until your next order.");
		}
		return Dropped;
	}
}
