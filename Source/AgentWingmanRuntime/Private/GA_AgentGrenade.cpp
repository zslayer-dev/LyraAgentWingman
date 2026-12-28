#include "GA_AgentGrenade.h"

#include "AIAgentGrenadeThrow.h"
#include "AIAgentSettings.h"
#include "AbilitySystemComponent.h"
#include "AgentWingmanLog.h"
#include "Animation/AnimMontage.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/ProjectileMovementComponent.h"
#include "GameplayEffect.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(GA_AgentGrenade)

UGA_AgentGrenade::UGA_AgentGrenade(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	// 인스턴싱은 부모가 InstancedPerActor로 둔다. 실행은 서버에서만.
	NetExecutionPolicy = EGameplayAbilityNetExecutionPolicy::ServerOnly;

	// 원본과 같은 태그라 Lyra의 태그 관계(투척 중 사격 차단)를 그대로 받는다. 태그는 DefaultGameplayTags.ini에 있다.
	SetAssetTags(FGameplayTagContainer(FGameplayTag::RequestGameplayTag(TEXT("Ability.Type.Action.Grenade"))));
}

UGameplayEffect* UGA_AgentGrenade::GetCooldownGameplayEffect() const
{
	// 어빌리티를 줄 때 실행기가 불러와 잡아 둔다(UAIAgentActionComponent::GrenadeAssets).
	const UClass* EffectClass = GetDefault<UAIAgentSettings>()->GrenadeCooldownEffect.Get();
	return EffectClass ? EffectClass->GetDefaultObject<UGameplayEffect>() : nullptr;
}

void UGA_AgentGrenade::ActivateAbility(const FGameplayAbilitySpecHandle Handle, const FGameplayAbilityActorInfo* ActorInfo,
	const FGameplayAbilityActivationInfo ActivationInfo, const FGameplayEventData* TriggerEventData)
{
	const UAIAgentSettings* Settings = GetDefault<UAIAgentSettings>();
	APawn* Thrower = ActorInfo ? Cast<APawn>(ActorInfo->AvatarActor.Get()) : nullptr;
	const FGameplayAbilityTargetData* Data = TriggerEventData ? TriggerEventData->TargetData.Get(0) : nullptr;
	const FAIAgentGrenadeTargetData* LaunchData = Data && Data->GetScriptStruct() == FAIAgentGrenadeTargetData::StaticStruct()
		? static_cast<const FAIAgentGrenadeTargetData*>(Data) : nullptr;

	// 커밋(쿨다운) 전에 거른다. 쿨다운 GE가 없으면 엔진이 쿨다운 없이 커밋하므로(GameplayAbility.cpp:1106~1113) 함께 본다.
	const TCHAR* Problem = nullptr;
	if (!Thrower || !Thrower->HasAuthority())
	{
		Problem = TEXT("NoAuthorityPawn");
	}
	else if (!LaunchData)
	{
		Problem = TEXT("NoLaunchData");
	}
	else if (!AgentWingman::Grenade::IsLaunchVelocityUsable(LaunchData->LaunchVelocity, Settings->GrenadeMaxSpeed))
	{
		Problem = TEXT("InvalidVelocity");
	}
	else if (!Settings->GrenadeProjectileClass.Get() || !GetCooldownGameplayEffect())
	{
		Problem = TEXT("AssetsNotLoaded");
	}
	else if (!CommitAbility(Handle, ActorInfo, ActivationInfo))
	{
		Problem = TEXT("CommitFailed");
	}

	AActor* Grenade = Problem ? nullptr : SpawnGrenade(*Thrower, *LaunchData);
	if (!Grenade)
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("Grenade cancelled: Reason=%s"), Problem ? Problem : TEXT("SpawnFailed"));
		CancelAbility(Handle, ActorInfo, ActivationInfo, /*bReplicateCancelAbility=*/true);
		return;
	}

	// 원본처럼 몽타주를 틀고 바로 끝낸다. 몽타주는 어빌리티가 끝나도 이어진다(기다릴 것이 없어 태스크 대신 직접 부른다).
	UAnimMontage* Montage = Settings->GrenadeThrowMontage.Get();
	UAbilitySystemComponent* AbilitySystem = ActorInfo->AbilitySystemComponent.Get();
	const float MontageSeconds = Montage && AbilitySystem ? AbilitySystem->PlayMontage(this, ActivationInfo, Montage, 1.f) : -1.f;

	UE_LOG(LogAgentWingman, Log, TEXT("Grenade launched: Projectile=%s Speed=%.0f Montage=%s Seconds=%.2f"),
		*GetNameSafe(Grenade), LaunchData->LaunchVelocity.Size(), *GetNameSafe(Montage), MontageSeconds);
	EndAbility(Handle, ActorInfo, ActivationInfo, /*bReplicateEndAbility=*/true, /*bWasCancelled=*/false);
}

AActor* UGA_AgentGrenade::SpawnGrenade(APawn& Thrower, const FAIAgentGrenadeTargetData& LaunchData)
{
	UWorld* World = Thrower.GetWorld();
	if (!World)
	{
		return nullptr;
	}

	FActorSpawnParameters SpawnInfo;
	SpawnInfo.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	// B_Grenade가 자기 팀 판정, 투척자 무시, 피해의 출처에 Instigator를 쓴다(핀 연결).
	SpawnInfo.Instigator = &Thrower;
	AActor* Grenade = World->SpawnActor<AActor>(GetDefault<UAIAgentSettings>()->GrenadeProjectileClass.Get(),
		AgentWingman::Grenade::GetSpawnLocation(Thrower), LaunchData.LaunchVelocity.Rotation(), SpawnInfo);
	UProjectileMovementComponent* Movement = Grenade ? Grenade->FindComponentByClass<UProjectileMovementComponent>() : nullptr;
	if (!Movement)
	{
		if (Grenade)
		{
			Grenade->Destroy();
		}
		return nullptr;
	}

	// BP 컴포넌트는 FinishSpawning 안에서 만들어지고 바로 초기화된다(Actor.cpp:4413~4420). 그래서 지연 스폰으로는 그 전에 값을 넣을 수 없다.
	// 초기화가 넣은 속도(InitialSpeed 2500, 피치 +8.53도)를 첫 틱 전에 이 인스턴스에서만 바꾼다. CDO는 건드리지 않는다.
	Movement->Velocity = LaunchData.LaunchVelocity;
	Movement->UpdateComponentVelocity();

	LastGrenade = Grenade;
	LastTargetPoint = LaunchData.TargetPoint;
	LastThrowSeconds = World->GetTimeSeconds();
	Movement->OnComponentDeactivated.AddDynamic(this, &ThisClass::HandleGrenadeMovementDeactivated);
	Grenade->OnDestroyed.AddDynamic(this, &ThisClass::HandleGrenadeDestroyed);

	if (const UPrimitiveComponent* Collision = Cast<UPrimitiveComponent>(Movement->UpdatedComponent))
	{
		UE_LOG(LogAgentWingman, Verbose, TEXT("Grenade collision: Component=%s ObjectType=%d Enabled=%d Pawn=%d WorldStatic=%d"), *GetNameSafe(Collision),
			static_cast<int32>(Collision->GetCollisionObjectType()), static_cast<int32>(Collision->GetCollisionEnabled()),
			static_cast<int32>(Collision->GetCollisionResponseToChannel(ECC_Pawn)), static_cast<int32>(Collision->GetCollisionResponseToChannel(ECC_WorldStatic)));
	}
	return Grenade;
}

void UGA_AgentGrenade::HandleGrenadeMovementDeactivated(UActorComponent* Component)
{
	const AActor* Grenade = Component ? Component->GetOwner() : nullptr;
	if (!Grenade || Grenade != LastGrenade.Get())
	{
		return;
	}

	const FVector Location = Grenade->GetActorLocation();
	UE_LOG(LogAgentWingman, Log, TEXT("Grenade exploded: Location=(%s) TargetError=%.0f After=%.2f"), *Location.ToCompactString(),
		FVector::Dist(Location, LastTargetPoint), Grenade->GetWorld() ? Grenade->GetWorld()->GetTimeSeconds() - LastThrowSeconds : 0.0);
	LastGrenade.Reset();
}

void UGA_AgentGrenade::HandleGrenadeDestroyed(AActor* DestroyedActor)
{
	if (DestroyedActor && DestroyedActor == LastGrenade.Get(/*bEvenIfPendingKill=*/true))
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("Grenade lost without exploding: %s Location=(%s)"), *GetNameSafe(DestroyedActor), *DestroyedActor->GetActorLocation().ToCompactString());
		LastGrenade.Reset();
	}
}
