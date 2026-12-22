#include "AIAgentWorldContext.h"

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
			if (Step.Action.Equals(MoveToTargetAction, ESearchCase::CaseSensitive) && Entry->Kind == KindWingman)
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

	FStepSelection SelectSteps(const FAIAgentPlan& Plan)
	{
		FStepSelection Selection;
		for (int32 Index = 0; Index < Plan.Steps.Num(); ++Index)
		{
			const FString& Action = Plan.Steps[Index].Action;
			if (Selection.ExecuteIndex == INDEX_NONE && Action.Equals(MoveToTargetAction, ESearchCase::CaseSensitive))
			{
				Selection.ExecuteIndex = Index;
				continue;
			}
			Selection.SkippedActions.Add(Action);
		}
		return Selection;
	}
}
