// 동료의 수류탄 투척 어빌리티(M3.3). Lyra의 GA_Grenade는 플레이어 카메라와 컨트롤 회전만 읽어 AI가 쓸 수 없다.
// Lyra의 B_Grenade, GE_Grenade_Cooldown, 투척 몽타주를 재사용한다(경로는 UAIAgentSettings).
// 경로 검사를 통과한 발사 속도를 이벤트 데이터로 받는다. 탄도를 다시 계산하지 않고 값이 쓸 만한지만 본다.
// 던지면 발동 호출 안에서 바로 끝난다. LyraGame이 Private 의존이라 헤더를 Private에 둔다.

#pragma once

#include "Abilities/GameplayAbilityTargetTypes.h"
#include "AbilitySystem/Abilities/LyraGameplayAbility.h"
#include "GA_AgentGrenade.generated.h"

class UActorComponent;

/** 발동 이벤트에 싣는 발사 값. 서버 안에서만 쓰고 복제하지 않는다. */
USTRUCT()
struct FAIAgentGrenadeTargetData : public FGameplayAbilityTargetData
{
	GENERATED_BODY()

	/** 월드 기준 발사 속도(cm/s). */
	UPROPERTY()
	FVector LaunchVelocity = FVector::ZeroVector;

	/** 노린 지점. 폭발 위치 로그의 오차 계산에만 쓴다. */
	UPROPERTY()
	FVector TargetPoint = FVector::ZeroVector;

	virtual UScriptStruct* GetScriptStruct() const override { return StaticStruct(); }
	virtual FString ToString() const override { return TEXT("FAIAgentGrenadeTargetData"); }
};

UCLASS()
class UGA_AgentGrenade : public ULyraGameplayAbility
{
	GENERATED_BODY()

public:
	UGA_AgentGrenade(const FObjectInitializer& ObjectInitializer);

	virtual UGameplayEffect* GetCooldownGameplayEffect() const override;

protected:
	virtual void ActivateAbility(const FGameplayAbilitySpecHandle Handle, const FGameplayAbilityActorInfo* ActorInfo, const FGameplayAbilityActivationInfo ActivationInfo,
		const FGameplayEventData* TriggerEventData) override;

private:
	/** 투사체를 만들고 발사 속도를 넣는다. 실패하면 nullptr. */
	AActor* SpawnGrenade(APawn& Thrower, const FAIAgentGrenadeTargetData& LaunchData);

	/** B_Grenade는 터질 때 ProjectileMovement를 끈다(핀 연결). 그 순간의 위치가 폭발 위치다. */
	UFUNCTION()
	void HandleGrenadeMovementDeactivated(UActorComponent* Component);

	/** 터졌다는 신호 없이 사라지면 경고한다(위치를 못 잰 것과 빗나간 것을 구분하려고). */
	UFUNCTION()
	void HandleGrenadeDestroyed(AActor* DestroyedActor);

	/** 마지막으로 던진 수류탄. 쿨다운(5초)이 신관(2초)보다 길어 하나만 기억해도 된다. */
	TWeakObjectPtr<AActor> LastGrenade;
	FVector LastTargetPoint = FVector::ZeroVector;
	double LastThrowSeconds = 0.0;
};
