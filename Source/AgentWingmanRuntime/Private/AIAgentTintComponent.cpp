#include "AIAgentTintComponent.h"

#include "AIAgentSettings.h"
#include "AgentWingmanLog.h"
#include "Components/MeshComponent.h"
#include "Engine/DataAsset.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerState.h"
#include "Materials/MaterialInterface.h"
#include "UObject/UnrealType.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(AIAgentTintComponent)

namespace AgentWingman::TintPrivate
{
	/** 색이 입혀졌는지 보는 기준 파라미터. Lyra 마네킹 재질과 팀 표시 에셋에 모두 있다. */
	static const FName ReferenceParameterName(TEXT("TeamColor"));

	/** 표시 에셋의 ColorParameters(TMap<FName, FLinearColor>)에서 기준 색을 찾는다. */
	static bool ReadReferenceColor(const UObject& Asset, FLinearColor& OutColor)
	{
		const FMapProperty* Map = CastField<FMapProperty>(Asset.GetClass()->FindPropertyByName(TEXT("ColorParameters")));
		const FNameProperty* KeyProperty = Map ? CastField<FNameProperty>(Map->KeyProp) : nullptr;
		const FStructProperty* ValueProperty = Map ? CastField<FStructProperty>(Map->ValueProp) : nullptr;
		if (!KeyProperty || !ValueProperty || ValueProperty->Struct != TBaseStructure<FLinearColor>::Get())
		{
			return false;
		}
		FScriptMapHelper_InContainer Helper(Map, &Asset);
		for (FScriptMapHelper::FIterator It(Helper); It; ++It)
		{
			if (*reinterpret_cast<const FName*>(Helper.GetKeyPtr(It)) == ReferenceParameterName)
			{
				OutColor = *reinterpret_cast<const FLinearColor*>(Helper.GetValuePtr(It));
				return true;
			}
		}
		return false;
	}

	/** ApplyToMeshComponent(UMeshComponent*) 모양이 맞는지. 다르면 부르지 않는다. */
	static bool IsApplyFunctionUsable(const UFunction* Function)
	{
		const FObjectProperty* Parameter = Function && Function->NumParms == 1 ? CastField<FObjectProperty>(Function->PropertyLink) : nullptr;
		return Parameter && Parameter->PropertyClass == UMeshComponent::StaticClass() && !Function->GetReturnProperty();
	}
}

UAIAgentTintComponent::UAIAgentTintComponent(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = false;
	// 같은 프레임에 Lyra가 팀 색을 입혔어도 그리기 전에 바로잡는다.
	PrimaryComponentTick.TickGroup = TG_PostUpdateWork;
}

void UAIAgentTintComponent::BeginPlay()
{
	Super::BeginPlay();

	const UWorld* World = GetWorld();
	if (World && World->GetNetMode() != NM_DedicatedServer && LoadDisplayAsset())
	{
		SetComponentTickEnabled(true);
	}
}

bool UAIAgentTintComponent::LoadDisplayAsset()
{
	using namespace AgentWingman::TintPrivate;

	const TSoftObjectPtr<UDataAsset>& Setting = GetDefault<UAIAgentSettings>()->WingmanDisplayAsset;
	if (Setting.IsNull())
	{
		UE_LOG(LogAgentWingman, Log, TEXT("Wingman tint off: WingmanDisplayAsset not set"));
		return false;
	}

	DisplayAsset = Setting.LoadSynchronous();
	ApplyFunction = DisplayAsset ? DisplayAsset->FindFunction(TEXT("ApplyToMeshComponent")) : nullptr;
	if (!DisplayAsset || !IsApplyFunctionUsable(ApplyFunction) || !ReadReferenceColor(*DisplayAsset, ReferenceColor))
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("Wingman tint off: %s is not a usable team display asset"), *Setting.ToString());
		return false;
	}
	return true;
}

bool UAIAgentTintComponent::NeedsTint(const UMeshComponent& Mesh) const
{
	for (int32 Index = 0; Index < Mesh.GetNumMaterials(); ++Index)
	{
		const UMaterialInterface* Material = Mesh.GetMaterial(Index);
		FLinearColor Color;
		// 알파는 보지 않는다. Lyra가 FVector로 넣으면서 버린다(LyraTeamDisplayAsset.cpp:46).
		if (Material && Material->GetVectorParameterValue(AgentWingman::TintPrivate::ReferenceParameterName, Color)
			&& !FVector(Color).Equals(FVector(ReferenceColor), UE_KINDA_SMALL_NUMBER))
		{
			return true;
		}
	}
	return false;
}

void UAIAgentTintComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	// 폰이 없는 동안(리스폰 대기)은 할 일이 없다.
	const APlayerState* PlayerState = Cast<APlayerState>(GetOwner());
	const APawn* Pawn = PlayerState ? PlayerState->GetPawn() : nullptr;
	if (!Pawn || !DisplayAsset || !ApplyFunction)
	{
		return;
	}

	// 보이는 몸은 폰의 자식 액터(외형 부품)에 있다. 무기는 자식 액터가 아니라서 들어가지 않는다.
	TInlineComponentArray<UMeshComponent*> Meshes;
	Pawn->GetComponents(Meshes, /*bIncludeFromChildActors=*/true);

	int32 AppliedCount = 0;
	for (UMeshComponent* Mesh : Meshes)
	{
		if (!Mesh || IgnoredMeshes.Contains(Mesh) || !NeedsTint(*Mesh))
		{
			continue;
		}
		struct { UMeshComponent* MeshComponent; } Parameters{ Mesh };
		DisplayAsset->ProcessEvent(ApplyFunction, &Parameters);
		if (NeedsTint(*Mesh))
		{
			IgnoredMeshes.Add(Mesh);
			UE_LOG(LogAgentWingman, Warning, TEXT("Wingman tint has no effect: Mesh=%s Pawn=%s"), *GetNameSafe(Mesh), *GetNameSafe(Pawn));
			continue;
		}
		++AppliedCount;
	}
	if (AppliedCount > 0)
	{
		UE_LOG(LogAgentWingman, Log, TEXT("Wingman tint applied: Asset=%s Pawn=%s Meshes=%d"), *GetNameSafe(DisplayAsset), *GetNameSafe(Pawn), AppliedCount);
	}
}
