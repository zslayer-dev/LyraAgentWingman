// 동료 색(M3.10). 같은 팀이라 플레이어와 똑같이 보이는 동료를, 메시 재질 값만 바꿔 구별되게 한다. 팀 ID는 바꾸지 않는다.
// 색은 설정 WingmanDisplayAsset(Lyra의 팀 표시 에셋)에서 읽고, 입히는 것도 그 에셋의 ApplyToMeshComponent에 맡긴다. 에셋은 읽기만 한다.
// Lyra는 팀이나 외형이 바뀔 때마다 팀 색을 다시 입힌다(B_Hero_ShooterMannequin). 그때를 하나씩 알아내는 대신 매 프레임 값을 비교해 다르면 다시 입힌다.
// 리스폰해도 남도록 동료의 PlayerState에 붙인다(UAIAgentGameStateComponent::SpawnWingman). 복제하지 않으므로 원격 클라이언트에서는 팀 색으로 보인다(M6).

#pragma once

#include "Components/ActorComponent.h"
#include "AIAgentTintComponent.generated.h"

class UDataAsset;
class UMeshComponent;

UCLASS()
class UAIAgentTintComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UAIAgentTintComponent(const FObjectInitializer& ObjectInitializer);

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

protected:
	virtual void BeginPlay() override;

private:
	/** 표시 에셋을 불러오고 기준 색을 읽는다. 쓸 수 없으면 false(팀 색 그대로 둔다). */
	bool LoadDisplayAsset();

	/** 기준 파라미터가 있는 재질 중 색이 다른 것이 있는지. */
	bool NeedsTint(const UMeshComponent& Mesh) const;

	UPROPERTY(Transient)
	TObjectPtr<UDataAsset> DisplayAsset;

	/** ULyraTeamDisplayAsset::ApplyToMeshComponent. export가 없는 클래스라 리플렉션으로 부른다. */
	UPROPERTY(Transient)
	TObjectPtr<UFunction> ApplyFunction;

	FLinearColor ReferenceColor = FLinearColor::Black;

	/** 입혀도 색이 바뀌지 않는 메시. 매 프레임 되풀이하지 않게 빼 둔다. */
	TSet<TWeakObjectPtr<const UMeshComponent>> IgnoredMeshes;
};
