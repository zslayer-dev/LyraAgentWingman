#include "AIAgentActionComponent.h"

#include "AIAgentAbilities.h"
#include "AIAgentGrenadeThrow.h"
#include "AIAgentMetrics.h"
#include "AIAgentSettings.h"
#include "AIAgentWorldContext.h"
#include "AIController.h"
#include "AbilitySystemComponent.h"
#include "AbilitySystemGlobals.h"
#include "AgentWingmanLog.h"
#include "Animation/AnimMontage.h"
#include "BehaviorTree/BehaviorTree.h"
#include "BehaviorTree/BehaviorTreeComponent.h"
#include "BrainComponent.h"
#include "Character/LyraHealthComponent.h"
#include "Engine/World.h"
#include "GA_AgentGrenade.h"
#include "AI/Navigation/NavAgentInterface.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerState.h"
#include "GameplayEffect.h"
#include "HAL/IConsoleManager.h"
#include "Navigation/PathFollowingComponent.h"
#include "NavigationData.h"
#include "TimerManager.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(AIAgentActionComponent)

static TAutoConsoleVariable<bool> CVarAgentWingmanFightWhileMoving(
	TEXT("AgentWingman.FightWhileMoving"),
	true,
	TEXT("1이면 동료가 이동하면서도 보이는 적을 쏜다. 0이면 이동을 마칠 때까지 쏘지 않는다. 다음에 시작하는 이동부터 적용."));

#if !(UE_BUILD_SHIPPING || UE_BUILD_TEST)
static TAutoConsoleVariable<float> CVarAgentWingmanDebugStepMaxSeconds(
	TEXT("AgentWingman.Debug.StepMaxSeconds"),
	0.f,
	TEXT("시험용: 0보다 크면 이동·어빌리티 단계의 최대 시간(초)을 이 값으로 바꾼다(HoldPosition의 선행 이동 포함, 지키는 시간은 제외). 다음에 시작하는 단계부터 적용(Development 전용)."));

static TAutoConsoleVariable<float> CVarAgentWingmanDebugAimHoldSeconds(
	TEXT("AgentWingman.Debug.AimHoldSeconds"),
	0.f,
	TEXT("시험용: 0보다 크면 CastAbility가 다 돌아선 뒤에도 조준을 시작한 때부터 이 시간(초)이 지나야 던진다. 조준 중 사망·시간 초과를 만들 때 쓴다(Development 전용)."));
#endif

namespace AgentWingman::ActionComponentPrivate
{
	/** 이동 중 목표 감시 주기(액터 목표가 사라지거나 죽어도 완료 콜백이 오지 않는다). */
	constexpr float TargetWatchIntervalSeconds = 0.25f;

	/** 스폰·리스폰·복귀 뒤 BT가 켜졌는지 보는 간격과 상한. */
	constexpr float BehaviorTreeWatchIntervalSeconds = 0.25f;
	constexpr double BehaviorTreeWatchTimeoutSeconds = 5.0;

	/** 다가가서 던지기: 길을 찾지 못했거나 이동이 끊겼을 때 다시 해 보기까지의 시간. */
	constexpr double ApproachRetrySeconds = 1.0;

	/** 따라다니기: 부분 경로로 이만큼(cm)도 다가가지 못하면 출발하지 않는다. */
	constexpr double FollowMinProgress = 100.0;

	/** 다가가면 풀릴 수 있는 투척 실패인지. */
	bool CanApproachFix(const FString& Reason)
	{
		return Reason == AgentWingman::Grenade::ReasonOutOfRange || Reason == AgentWingman::Grenade::ReasonPathBlocked;
	}

	const TCHAR* const StopLogicReason = TEXT("AgentWingman");

	/** OnRequestFinished 결과 -> 로그 Result 값. 성공 외에는 "Failed:<코드>". */
	FString DescribePathResult(const FPathFollowingResult& Result)
	{
		switch (Result.Code)
		{
		case EPathFollowingResult::Success: return TEXT("Success");
		case EPathFollowingResult::Blocked: return TEXT("Failed:Blocked");
		case EPathFollowingResult::OffPath: return TEXT("Failed:OffPath");
		case EPathFollowingResult::Aborted: return TEXT("Failed:Aborted");
		case EPathFollowingResult::Invalid: return TEXT("Failed:Invalid");
		default: return FString::Printf(TEXT("Failed:Code%d"), static_cast<int32>(Result.Code));
		}
	}

	const TCHAR* DescribeRequestCode(EPathFollowingRequestResult::Type Code)
	{
		switch (Code)
		{
		case EPathFollowingRequestResult::RequestSuccessful: return TEXT("RequestSuccessful");
		case EPathFollowingRequestResult::AlreadyAtGoal: return TEXT("AlreadyAtGoal");
		case EPathFollowingRequestResult::Failed: return TEXT("Failed");
		default: return TEXT("Unknown");
		}
	}

	bool IsPawnAlive(const APawn* Pawn)
	{
		if (!IsValid(Pawn))
		{
			return false;
		}
		const ULyraHealthComponent* Health = ULyraHealthComponent::FindHealthComponent(Pawn);
		return !Health || !Health->IsDeadOrDying();
	}

	/** 목표가 플레이어면 길이 끝까지 이어지지 않아도 되는 거리(cm). 그 밖의 목표(거점 등)는 0 = 실제로 닿아야 한다. */
	float GetAllowedGoalGap(const AActor* Target)
	{
		const APawn* TargetPawn = Cast<APawn>(Target);
		return TargetPawn && TargetPawn->IsPlayerControlled() ? FMath::Max(GetDefault<UAIAgentSettings>()->PlayerApproachMaxGap, 0.f) : 0.f;
	}

	/** 길찾기가 쓰는 위치(캐릭터면 발). */
	FVector GetNavLocation(const AActor& Actor)
	{
		const INavAgentInterface* NavAgent = Cast<const INavAgentInterface>(&Actor);
		return NavAgent ? NavAgent->GetNavAgentLocation() : Actor.GetActorLocation();
	}

	/** 단계의 이동과 따라다니기가 같이 쓰는 이동 요청. */
	FAIMoveRequest MakeMoveRequest(AActor& Target)
	{
		FAIMoveRequest MoveRequest(&Target);
		MoveRequest.SetUsePathfinding(true);
		// 부분 경로는 끝까지 가면 Success로 온다(PathFollowingComponent.cpp:1039~1043). 그래서 플레이어에게 갈 때만 켜고,
		// 길의 끝이 플레이어와 얼마나 떨어졌는지는 부르는 쪽이 직접 본다.
		const bool bAllowGap = GetAllowedGoalGap(&Target) > 0.f;
		MoveRequest.SetAllowPartialPath(bAllowGap);
		MoveRequest.SetRequireNavigableEndLocation(!bAllowGap);
		MoveRequest.SetCanStrafe(false);
		MoveRequest.SetAcceptanceRadius(GetDefault<UAIAgentSettings>()->MoveAcceptanceRadius);
		return MoveRequest;
	}
}

UAIAgentActionComponent::UAIAgentActionComponent(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
}

AAIController* UAIAgentActionComponent::GetAIController() const
{
	return GetController<AAIController>();
}

void UAIAgentActionComponent::BeginPlay()
{
	Super::BeginPlay();

	const AActor* Owner = GetOwner();
	UE_LOG(LogAgentWingman, Log, TEXT("AIAgentActionComponent BeginPlay: Owner=%s HasAuthority=%d"),
		*GetNameSafe(Owner), Owner ? Owner->HasAuthority() : 0);

	if (!HasAuthority())
	{
		return;
	}

	AAIController* Controller = GetAIController();
	if (!Controller)
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("AIAgentActionComponent: owner is not an AAIController (%s)"), *GetNameSafe(Owner));
		return;
	}

	// 완료 콜백은 한 번만 묶고 ExpectedMoveId로 거른다.
	if (UPathFollowingComponent* PathFollowing = Controller->GetPathFollowingComponent())
	{
		MoveFinishedHandle = PathFollowing->OnRequestFinished.AddUObject(this, &ThisClass::HandleMoveRequestFinished);
	}

	// 빙의 해제 때는 이동 완료 콜백이 오지 않는다.
	Controller->OnPossessedPawnChanged.AddDynamic(this, &ThisClass::HandlePossessedPawnChanged);
	bPossessedPawnChangedBound = true;

	// 이미 폰이 있으면 바로 준다. 아니면 빙의 때(HandlePossessedPawnChanged).
	if (Controller->GetPawn())
	{
		EnsureGrenadeAbility();
	}
}

void UAIAgentActionComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	// 월드가 내려가는 중이라 StopMovement·BT 복귀는 하지 않는다.
	AbortQueue(AgentWingman::Queue::EQueueResult::Cancelled, TEXT("Cancelled"), EBTAfterQueue::KeepStopped, /*bStopMovement=*/false);
	OnQueueFinished.Unbind();
	OnStepActivity.Unbind();
	RemoveGrenadeAbility();

	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearAllTimersForObject(this);
	}
	UnbindPawnDeath();

	if (AAIController* Controller = GetAIController())
	{
		if (UPathFollowingComponent* PathFollowing = Controller->GetPathFollowingComponent())
		{
			PathFollowing->OnRequestFinished.Remove(MoveFinishedHandle);
		}
		if (bPossessedPawnChangedBound)
		{
			Controller->OnPossessedPawnChanged.RemoveDynamic(this, &ThisClass::HandlePossessedPawnChanged);
		}
	}
	MoveFinishedHandle.Reset();
	bPossessedPawnChangedBound = false;
	ExpectedMoveId = FAIRequestID();

	Super::EndPlay(EndPlayReason);
}

bool UAIAgentActionComponent::StartPlan(int32 RequestId, TArray<AgentWingman::Queue::FStep> Steps, double CommandReceivedSeconds,
	FString& OutReason)
{
	using namespace AgentWingman::ActionComponentPrivate;
	using namespace AgentWingman::Queue;

	AAIController* Controller = GetAIController();
	UWorld* World = GetWorld();
	if (!HasAuthority() || !Controller || !World)
	{
		OutReason = TEXT("NoAuthority");
		return false;
	}

	APawn* Pawn = Controller->GetPawn();
	if (!IsPawnAlive(Pawn))
	{
		OutReason = Pawn ? TEXT("WingmanDead") : TEXT("NoWingmanPawn");
		return false;
	}

	if (Steps.IsEmpty())
	{
		// 부른 쪽이 먼저 거른다. 방어.
		OutReason = TEXT("NoSteps");
		return false;
	}

	// 여기서부터는 반드시 시작한다. 진행 중인 큐를 먼저 끝낸다. CloseRunningStep이 ID를 무효화한 뒤 StopMovement를 부르므로
	// 그 안에서 동기로 오는 이전 ID의 Aborted는 걸러진다. BT는 아래에서 첫 단계에 맞춘다.
	AbortQueue(EQueueResult::Replaced, TEXT("Replaced"), EBTAfterQueue::KeepStopped, /*bStopMovement=*/true);

	// 이전 큐의 BT 복귀가 다음 틱에 예약돼 있으면 취소한다(BT는 아직 멈춰 있다).
	World->GetTimerManager().ClearTimer(RestoreTimerHandle);

	Controller->StopMovement();
	PrepareBehaviorTree(RequestId, Steps[0]);

	// 사망 감시는 큐가 끝날 때까지 유지한다(단계 사이에 죽어도 안다).
	BindPawnDeath(Pawn);

	ExpectedMoveId = FAIRequestID();
	CommandSeconds = CommandReceivedSeconds;
	Queue.Start(RequestId, MoveTemp(Steps));
	UE_LOG(LogAgentWingman, Log, TEXT("Queue %d started: Steps=%d"), RequestId, Queue.GetStepCount());

	StartNextStep();
	return true;
}

void UAIAgentActionComponent::StartNextStep()
{
	using namespace AgentWingman::Queue;

	NextStepTimerHandle.Invalidate();

	const uint32 Serial = Queue.BeginNextStep();
	const FStep* CurrentStep = Queue.GetCurrentStep();
	UWorld* World = GetWorld();
	if (Serial == 0 || !CurrentStep || !World)
	{
		return;
	}

	const FStep Step = *CurrentStep;
	StepStartMs = (FPlatformTime::Seconds() - CommandSeconds) * 1000.0;
	MoveStartMs = -1.0;
	UE_LOG(LogAgentWingman, Log, TEXT("Step %d/%d started: %s Target=%s%s"), Queue.GetRequestId(), Queue.GetStepNumber(), *Step.Action,
		Step.TargetId.IsEmpty() ? TEXT("(here)") : *Step.TargetId, Step.AbilityId.IsEmpty() ? TEXT("") : *(TEXT(" Ability=") + Step.AbilityId));
	OnStepActivity.ExecuteIfBound(Queue.GetRequestId(), Step, Queue.GetStepNumber(), Queue.GetStepCount(), EStepPhase::Started);

	// 앞 단계를 하는 동안 대상이 사라졌거나 죽었을 수 있다.
	if (!IsStepTargetUsable(Step))
	{
		FinishStep(Serial, TEXT("TargetLost"), /*bStopMovement=*/false);
		return;
	}

	StartStepTimeout(Serial, Step);

	// BT를 켜면 StopMovement를 부르므로 이동을 걸기 전에 한다. 첫 단계는 StartPlan이 이미 맞췄다.
	PrepareBehaviorTree(Queue.GetRequestId(), Step);

	if (StepNeedsMove(Step))
	{
		ExecuteMoveStep(Serial, Step);
		return;
	}
	if (Step.Action.Equals(AgentWingman::WorldContext::HoldPositionAction, ESearchCase::CaseSensitive))
	{
		BeginHold(Serial, FString());
		return;
	}
	if (Step.Action.Equals(AgentWingman::WorldContext::CastAbilityAction, ESearchCase::CaseSensitive))
	{
		ExecuteCastStep(Serial, Step);
		return;
	}
	if (IsFollowStep(Step))
	{
		ExecuteFollowStep(Serial, Step);
		return;
	}

	// 실행 전 검증(ValidatePlanForExecution)이 막으므로 오지 않아야 한다. 방어.
	FinishStep(Serial, TEXT("UnsupportedStep"), /*bStopMovement=*/false);
}

void UAIAgentActionComponent::StartStepTimeout(uint32 Serial, const AgentWingman::Queue::FStep& Step)
{
	UWorld* World = GetWorld();
	float DebugMaxSeconds = 0.f;
#if !(UE_BUILD_SHIPPING || UE_BUILD_TEST)
	DebugMaxSeconds = CVarAgentWingmanDebugStepMaxSeconds.GetValueOnGameThread();
#endif
	const float MaxSeconds = AgentWingman::Queue::ResolveStepMaxSeconds(Step, GetDefault<UAIAgentSettings>()->MoveMaxSeconds, DebugMaxSeconds);
	if (World && MaxSeconds > 0.f)
	{
		World->GetTimerManager().SetTimer(StepTimeoutTimerHandle,
			FTimerDelegate::CreateUObject(this, &ThisClass::HandleStepTimeout, Serial), MaxSeconds, false);
	}
}

void UAIAgentActionComponent::ExecuteMoveStep(uint32 Serial, const AgentWingman::Queue::FStep& Step)
{
	using namespace AgentWingman::ActionComponentPrivate;

	AAIController* Controller = GetAIController();
	UWorld* World = GetWorld();
	AActor* Target = Step.Target.Get();
	if (!Controller || !World || !Target)
	{
		FinishStep(Serial, TEXT("Failed:NoController"), /*bStopMovement=*/false);
		return;
	}

	ClearFocusForStep(*Controller);

	// 이동 방향을 보게(싸우는 중이면 BT의 Gameplay 포커스가 이겨 적을 본다): 컨트롤러 bAllowStrafe는 RequestMove 뒤에야 갱신되므로 먼저 끈다.
	Controller->bAllowStrafe = false;

	// 길의 끝이 플레이어와 얼마나 떨어졌는지를 출발 전(아래)과 도착 뒤(HandleMoveRequestFinished)에 본다.
	const float AllowedGoalGap = GetAllowedGoalGap(Target);
	const FAIMoveRequest MoveRequest = MakeMoveRequest(*Target);

	// 반환값을 먼저 본다. AlreadyAtGoal·Failed는 이 호출 안에서 완료가 방송되지만 ExpectedMoveId가 Invalid라 걸러진다.
	const FPathFollowingRequestResult MoveResult = Controller->MoveTo(MoveRequest);
	MoveStartMs = (FPlatformTime::Seconds() - CommandSeconds) * 1000.0;

	if (AllowedGoalGap > 0.f && MoveResult.Code == EPathFollowingRequestResult::RequestSuccessful)
	{
		const UPathFollowingComponent* PathFollowing = Controller->GetPathFollowingComponent();
		const FNavPathSharedPtr Path = PathFollowing ? PathFollowing->GetPath() : nullptr;
		const double GoalGap = Path.IsValid() && !Path->GetPathPoints().IsEmpty()
			? FVector::Dist(Path->GetPathPoints().Last().Location, GetNavLocation(*Target)) : 0.0;
		if (GoalGap > AllowedGoalGap)
		{
			UE_LOG(LogAgentWingman, Log, TEXT("Move %d started: Target=%s Actor=%s Code=Unreachable GoalGap=%.0f"),
				Queue.GetRequestId(), *Step.TargetId, *GetNameSafe(Target), GoalGap);
			// ExpectedMoveId가 아직 Invalid라 이 정지의 콜백은 걸러진다.
			FinishStep(Serial, TEXT("Failed:Unreachable"), /*bStopMovement=*/true);
			return;
		}
	}

	UE_LOG(LogAgentWingman, Log, TEXT("Move %d started: Target=%s Actor=%s Code=%s"),
		Queue.GetRequestId(), *Step.TargetId, *GetNameSafe(Target), DescribeRequestCode(MoveResult.Code));

	switch (MoveResult.Code)
	{
	case EPathFollowingRequestResult::RequestSuccessful:
		ExpectedMoveId = MoveResult.MoveId;
		World->GetTimerManager().SetTimer(TargetWatchTimerHandle, FTimerDelegate::CreateUObject(this, &ThisClass::TickTargetWatch),
			TargetWatchIntervalSeconds, true);
		break;

	case EPathFollowingRequestResult::AlreadyAtGoal:
		FinishMove(Serial, TEXT("AlreadyAtGoal"));
		break;

	case EPathFollowingRequestResult::Failed:
	default:
		// 경로 없음(부분 경로 끔) 포함.
		FinishStep(Serial, TEXT("Failed"), /*bStopMovement=*/false);
		break;
	}
}

void UAIAgentActionComponent::ExecuteCastStep(uint32 Serial, const AgentWingman::Queue::FStep& Step)
{
	AAIController* Controller = GetAIController();
	const UWorld* World = GetWorld();
	AActor* Target = Step.Target.Get();
	if (!Controller || !World)
	{
		FinishStep(Serial, TEXT("Failed:NoController"), /*bStopMovement=*/false);
		return;
	}
	if (!Target)
	{
		FinishStep(Serial, TEXT("TargetLost"), /*bStopMovement=*/false);
		return;
	}
	if (!AgentWingman::Abilities::FindRule(Step.AbilityId))
	{
		// 실행 전 검증이 막으므로 오지 않아야 한다. 방어.
		FinishStep(Serial, TEXT("AbilityNotAllowed:") + Step.AbilityId, /*bStopMovement=*/false);
		return;
	}

	// ExpectedMoveId가 Invalid라 이 정지의 콜백은 걸러진다.
	Controller->StopMovement();

	// 쿨다운이면 돌아서지 않고 끝낸다. 허용 목록이 Grenade 하나라 바로 수류탄 함수를 부른다.
	FString Reason;
	if (!CheckGrenadeReady(Reason))
	{
		FinishStep(Serial, Reason, /*bStopMovement=*/false);
		return;
	}

	BeginAim(Serial, *Controller, Step.TargetId, *Target);
}

void UAIAgentActionComponent::BeginAim(uint32 Serial, AAIController& Controller, const FString& TargetId, AActor& Target)
{
	// 좌표가 아니라 액터를 본다(움직이는 적을 따라간다). 컨트롤러가 다음 틱에 몸통 Yaw를 맞춘다.
	Controller.ClearFocus(EAIFocusPriority::Gameplay);
	Controller.SetFocus(&Target, ExecutorFocusPriority);
	AimStartSeconds = Controller.GetWorld()->GetTimeSeconds();
	UE_LOG(LogAgentWingman, Log, TEXT("Aim %d started: Target=%s Actor=%s"), Queue.GetRequestId(), *TargetId, *GetNameSafe(&Target));
	ScheduleAimTick(Serial);
}

void UAIAgentActionComponent::ScheduleAimTick(uint32 Serial)
{
	if (UWorld* World = GetWorld())
	{
		AimTimerHandle = World->GetTimerManager().SetTimerForNextTick(FTimerDelegate::CreateUObject(this, &ThisClass::TickAim, Serial));
	}
}

void UAIAgentActionComponent::TickAim(uint32 Serial)
{
	AimTimerHandle.Invalidate();

	const AgentWingman::Queue::FStep* Step = Queue.IsCurrentStep(Serial) ? Queue.GetCurrentStep() : nullptr;
	const UWorld* World = GetWorld();
	if (!Step || !World)
	{
		return;
	}

	const AAIController* Controller = GetAIController();
	const APawn* Pawn = Controller ? Controller->GetPawn() : nullptr;
	if (!Pawn)
	{
		AbortQueueForPawnLoss();
		return;
	}
	// IsStepTargetUsable은 대상 ID가 없는 단계도 통과시키므로 액터가 있는지도 본다.
	const AActor* Target = Step->Target.Get();
	if (!Target || !AgentWingman::Queue::IsStepTargetUsable(*Step))
	{
		FinishStep(Serial, TEXT("TargetLost"), /*bStopMovement=*/false);
		return;
	}
	const AgentWingman::Abilities::FAbilityRule* Rule = AgentWingman::Abilities::FindRule(Step->AbilityId);
	if (!Rule)
	{
		FinishStep(Serial, TEXT("AbilityNotAllowed:") + Step->AbilityId, /*bStopMovement=*/false);
		return;
	}

	const double YawError = FMath::Abs(FMath::FindDeltaAngleDegrees(Pawn->GetActorRotation().Yaw,
		(Target->GetActorLocation() - Pawn->GetActorLocation()).Rotation().Yaw));
	const double AimSeconds = World->GetTimeSeconds() - AimStartSeconds;
	double HoldSeconds = 0.0;
#if !(UE_BUILD_SHIPPING || UE_BUILD_TEST)
	HoldSeconds = CVarAgentWingmanDebugAimHoldSeconds.GetValueOnGameThread();
#endif
	if (YawError > Rule->AimToleranceDegrees || AimSeconds < HoldSeconds)
	{
		// 끝내 못 맞추면 단계의 최대 시간(Timeout)이 끝낸다.
		ScheduleAimTick(Serial);
		return;
	}
	UE_LOG(LogAgentWingman, Log, TEXT("Aim %d done: YawError=%.1f Seconds=%.2f"), Queue.GetRequestId(), YawError, AimSeconds);

	AgentWingman::Grenade::FThrow Throw;
	FString Reason;
	const bool bPlanned = PlanGrenade(Target, Throw, Reason);
	if (!bPlanned && AgentWingman::ActionComponentPrivate::CanApproachFix(Reason) && StartApproach(Serial, Reason))
	{
		return;
	}
	const bool bThrown = bPlanned && ThrowGrenade(Throw, Reason);
	// 발동하는 동안 큐가 끝났으면 일련번호가 달라 무시된다. 던지면 끝이고 명중은 기다리지 않는다.
	FinishStep(Serial, bThrown ? FString(TEXT("Success")) : Reason, /*bStopMovement=*/false);
}

bool UAIAgentActionComponent::StartApproach(uint32 Serial, const FString& Reason)
{
	const AgentWingman::Queue::FStep* Step = Queue.IsCurrentStep(Serial) ? Queue.GetCurrentStep() : nullptr;
	AAIController* Controller = GetAIController();
	UWorld* World = GetWorld();
	if (!Step || !Controller || !World)
	{
		return false;
	}

	// 조준하는 사이 다시 막혀 여러 번 올 수 있다. 시간은 처음 다가가기 시작한 때부터 센다.
	const double Now = World->GetTimeSeconds();
	if (ApproachDeadlineSeconds < 0.0)
	{
		float Seconds = GetDefault<UAIAgentSettings>()->GrenadeApproachSeconds;
#if !(UE_BUILD_SHIPPING || UE_BUILD_TEST)
		const float DebugMaxSeconds = CVarAgentWingmanDebugStepMaxSeconds.GetValueOnGameThread();
		if (Seconds > 0.f && DebugMaxSeconds > 0.f)
		{
			Seconds = DebugMaxSeconds;
		}
#endif
		ApproachDeadlineSeconds = Now + FMath::Max(Seconds, 0.f);
	}
	if (Now >= ApproachDeadlineSeconds)
	{
		return false;
	}

	// 조준의 최대 시간은 다시 조준할 때 새로 건다. 그동안은 ApproachDeadlineSeconds가 끝낸다.
	World->GetTimerManager().ClearTimer(StepTimeoutTimerHandle);
	UE_LOG(LogAgentWingman, Log, TEXT("Approach %d started: Target=%s Reason=%s Remaining=%.1f"), Queue.GetRequestId(), *Step->TargetId, *Reason, ApproachDeadlineSeconds - Now);

	// BT를 켜면 StopMovement를 부르므로 이동을 걸기 전에 한다.
	PrepareBehaviorTree(Queue.GetRequestId(), *Step, /*bForApproach=*/true);
	ClearFocusForStep(*Controller);
	bApproaching = true;
	ApproachRetryAtSeconds = 0.0;
	OnStepActivity.ExecuteIfBound(Queue.GetRequestId(), *Step, Queue.GetStepNumber(), Queue.GetStepCount(), AgentWingman::Queue::EStepPhase::Approaching);

	World->GetTimerManager().SetTimer(ApproachTimerHandle, FTimerDelegate::CreateUObject(this, &ThisClass::TickApproach, Serial),
		AgentWingman::ActionComponentPrivate::TargetWatchIntervalSeconds, true);
	MoveForApproach(*Step);
	return true;
}

void UAIAgentActionComponent::MoveForApproach(const AgentWingman::Queue::FStep& Step)
{
	using namespace AgentWingman::ActionComponentPrivate;

	AAIController* Controller = GetAIController();
	const UWorld* World = GetWorld();
	AActor* Target = Step.Target.Get();
	if (!Controller || !World || !Target)
	{
		return;
	}

	Controller->bAllowStrafe = false;
	// 반환값을 먼저 본다(ExecuteMoveStep과 같은 이유).
	ExpectedMoveId = FAIRequestID();
	const FPathFollowingRequestResult MoveResult = Controller->MoveTo(MakeMoveRequest(*Target));
	if (MoveResult.Code == EPathFollowingRequestResult::RequestSuccessful)
	{
		ExpectedMoveId = MoveResult.MoveId;
		return;
	}
	// 적이 뛰어올랐을 때처럼 잠깐 길이 없을 수 있다. 서서 다시 해 본다.
	ApproachRetryAtSeconds = World->GetTimeSeconds() + ApproachRetrySeconds;
	UE_LOG(LogAgentWingman, Log, TEXT("Approach %d waiting: Result=%s"), Queue.GetRequestId(), DescribeRequestCode(MoveResult.Code));
}

void UAIAgentActionComponent::TickApproach(uint32 Serial)
{
	using namespace AgentWingman::ActionComponentPrivate;

	const AgentWingman::Queue::FStep* Step = Queue.IsCurrentStep(Serial) ? Queue.GetCurrentStep() : nullptr;
	AAIController* Controller = GetAIController();
	UWorld* World = GetWorld();
	if (!Step || !Controller || !World)
	{
		return;
	}
	const APawn* Pawn = Controller->GetPawn();
	if (!Pawn)
	{
		AbortQueueForPawnLoss();
		return;
	}
	if (!IsPawnAlive(Pawn))
	{
		// 큐는 HandleWingmanDeathStarted가 끝낸다.
		return;
	}
	AActor* Target = Step->Target.Get();
	if (!Target || !AgentWingman::Queue::IsStepTargetUsable(*Step))
	{
		FinishStep(Serial, TEXT("TargetLost"), /*bStopMovement=*/true);
		return;
	}

	const double Now = World->GetTimeSeconds();
	const bool bLastTry = Now >= ApproachDeadlineSeconds;
	AgentWingman::Grenade::FThrow Throw;
	FString Reason;
	// 자주 재므로 마지막에만 자세한 이유를 남긴다.
	if (PlanGrenade(Target, Throw, Reason, /*bLog=*/bLastTry))
	{
		UE_LOG(LogAgentWingman, Log, TEXT("Approach %d done: Distance=%.0f Remaining=%.1f"), Queue.GetRequestId(),
			FVector::Dist(Pawn->GetActorLocation(), Target->GetActorLocation()), ApproachDeadlineSeconds - Now);
		// ID를 먼저 무효화해 아래 정지의 콜백을 거른다.
		StopApproach();
		PrepareBehaviorTree(Queue.GetRequestId(), *Step);
		Controller->StopMovement();
		StartStepTimeout(Serial, *Step);
		OnStepActivity.ExecuteIfBound(Queue.GetRequestId(), *Step, Queue.GetStepNumber(), Queue.GetStepCount(), AgentWingman::Queue::EStepPhase::Started);
		// 멈추고 돌아선 자리에서 다시 재고 던진다(TickAim).
		BeginAim(Serial, *Controller, Step->TargetId, *Target);
		return;
	}
	if (bLastTry || !CanApproachFix(Reason))
	{
		FinishStep(Serial, Reason, /*bStopMovement=*/true);
		return;
	}

	if (ExpectedMoveId.IsValid() && Controller->GetMoveStatus() == EPathFollowingStatus::Idle)
	{
		// 완료 콜백 없이 멈춘 경우.
		ExpectedMoveId = FAIRequestID();
	}
	if (!ExpectedMoveId.IsValid() && Now >= ApproachRetryAtSeconds)
	{
		MoveForApproach(*Step);
	}
}

void UAIAgentActionComponent::StopApproach()
{
	bApproaching = false;
	ExpectedMoveId = FAIRequestID();
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(ApproachTimerHandle);
	}
}

void UAIAgentActionComponent::FinishMove(uint32 Serial, const FString& MoveResult)
{
	const AgentWingman::Queue::FStep* Step = Queue.IsCurrentStep(Serial) ? Queue.GetCurrentStep() : nullptr;
	if (Step && Step->Action.Equals(AgentWingman::WorldContext::HoldPositionAction, ESearchCase::CaseSensitive)
		&& AgentWingman::Queue::IsStepSuccess(MoveResult))
	{
		BeginHold(Serial, MoveResult);
		return;
	}

	// 이동은 이미 끝났으므로 StopMovement는 부르지 않는다.
	FinishStep(Serial, MoveResult, /*bStopMovement=*/false);
}

void UAIAgentActionComponent::BeginHold(uint32 Serial, const FString& MoveResult)
{
	const AgentWingman::Queue::FStep* Step = Queue.IsCurrentStep(Serial) ? Queue.GetCurrentStep() : nullptr;
	AAIController* Controller = GetAIController();
	UWorld* World = GetWorld();
	if (!Step || !Controller || !World)
	{
		FinishStep(Serial, TEXT("Failed:NoController"), /*bStopMovement=*/false);
		return;
	}

	// 선행 이동은 여기서 끝난다. 이동의 최대 시간과 대상 감시는 지키는 동안 쓰지 않는다(대상을 계속 따라가지 않는다).
	ExpectedMoveId = FAIRequestID();
	World->GetTimerManager().ClearTimer(TargetWatchTimerHandle);
	World->GetTimerManager().ClearTimer(StepTimeoutTimerHandle);
	AppendMoveMetrics(MoveResult, (FPlatformTime::Seconds() - CommandSeconds) * 1000.0);

	ClearFocusForStep(*Controller);

	OnStepActivity.ExecuteIfBound(Queue.GetRequestId(), *Step, Queue.GetStepNumber(), Queue.GetStepCount(), AgentWingman::Queue::EStepPhase::Holding);

	if (Step->DurationSeconds <= 0.f)
	{
		// 마지막 단계만 여기로 온다(실행 전 검증). 큐가 끝나며 BT가 돌아오고, 새 명령까지 자리를 지킨다.
		FinishStep(Serial, AgentWingman::Queue::HoldingResult, /*bStopMovement=*/false);
		return;
	}

	UE_LOG(LogAgentWingman, Log, TEXT("Step %d/%d holding: Seconds=%.2f"), Queue.GetRequestId(), Queue.GetStepNumber(), Step->DurationSeconds);
	// 이동 완료 콜백 안에서 RestartLogic을 부르지 않는다.
	HoldStartTimerHandle = World->GetTimerManager().SetTimerForNextTick(FTimerDelegate::CreateUObject(this, &ThisClass::StartHoldBehaviorTree, Serial));
	World->GetTimerManager().SetTimer(HoldTimerHandle, FTimerDelegate::CreateUObject(this, &ThisClass::HandleHoldFinished, Serial), Step->DurationSeconds, false);
}

void UAIAgentActionComponent::StartHoldBehaviorTree(uint32 Serial)
{
	HoldStartTimerHandle.Invalidate();

	AAIController* Controller = GetAIController();
	// 이동하면서 이미 켜져 있었으면 다시 시작하지 않는다. 다시 시작하면 사격이 끊긴다.
	if (bBehaviorTreeStoppedByExecutor && Queue.IsCurrentStep(Serial) && Controller && AgentWingman::ActionComponentPrivate::IsPawnAlive(Controller->GetPawn()))
	{
		StartBehaviorTreeLogic(*Controller);
	}
}

void UAIAgentActionComponent::HandleHoldFinished(uint32 Serial)
{
	if (!Queue.IsCurrentStep(Serial))
	{
		return;
	}

	// 켜 둔 BT는 그대로 둔다. 다음 단계가 있으면 그 단계가 시작할 때 맞춘다(PrepareBehaviorTree).
	// 시간이 아주 짧아 BT가 아직 켜지지 않았으면, 켜기 예약은 CloseRunningStep이 지우고 복귀는 CloseQueue가 한다.
	FinishStep(Serial, TEXT("Success"), /*bStopMovement=*/false);
}

void UAIAgentActionComponent::ExecuteFollowStep(uint32 Serial, const AgentWingman::Queue::FStep& Step)
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	FollowState = EFollowState::None;
	FollowPawn.Reset();
	FollowRetryAtSeconds = 0.0;
	World->GetTimerManager().SetTimer(FollowTimerHandle, FTimerDelegate::CreateUObject(this, &ThisClass::TickFollow, Serial),
		AgentWingman::ActionComponentPrivate::TargetWatchIntervalSeconds, true);
	TickFollow(Serial);
}

void UAIAgentActionComponent::TickFollow(uint32 Serial)
{
	using namespace AgentWingman::ActionComponentPrivate;

	const AgentWingman::Queue::FStep* Step = Queue.IsCurrentStep(Serial) ? Queue.GetCurrentStep() : nullptr;
	AAIController* Controller = GetAIController();
	const UWorld* World = GetWorld();
	if (!Step || !Controller || !World)
	{
		return;
	}
	const APawn* Pawn = Controller->GetPawn();
	if (!Pawn)
	{
		AbortQueueForPawnLoss();
		return;
	}
	if (!IsPawnAlive(Pawn))
	{
		// 큐는 HandleWingmanDeathStarted가 끝낸다.
		return;
	}

	const AController* PlayerController = Step->FollowController.Get();
	if (!PlayerController)
	{
		FinishStep(Serial, TEXT("TargetLost"), /*bStopMovement=*/true);
		return;
	}
	APawn* PlayerPawn = PlayerController->GetPawn();
	if (!IsPawnAlive(PlayerPawn))
	{
		if (FollowState != EFollowState::PlayerDead)
		{
			StandFollow(Serial, EFollowState::PlayerDead, FString(), /*bStopMovement=*/FollowState == EFollowState::Moving);
		}
		return;
	}
	if (FollowPawn.Get() != PlayerPawn)
	{
		if (FollowState == EFollowState::Moving)
		{
			// 옛 폰으로 가던 이동이다. ID를 먼저 무효화해 이 정지의 콜백을 거른다.
			ExpectedMoveId = FAIRequestID();
			Controller->StopMovement();
			FollowState = EFollowState::None;
		}
		FollowPawn = PlayerPawn;
		FollowRetryAtSeconds = 0.0;
		UE_LOG(LogAgentWingman, Log, TEXT("Follow %d target: Actor=%s"), Queue.GetRequestId(), *GetNameSafe(PlayerPawn));
	}

	const double Distance = FVector::Dist(GetNavLocation(*Pawn), GetNavLocation(*PlayerPawn));
	if (FollowState == EFollowState::Moving)
	{
		// 움직이는 플레이어를 쫓는 것은 엔진이 한다(목표 액터가 옮겨 가면 다시 길을 찾는다). 완료 콜백 없이 멈춘 경우만 여기서 잡는다.
		if (Controller->GetMoveStatus() == EPathFollowingStatus::Idle)
		{
			ScheduleFollowRetry();
			StandFollow(Serial, EFollowState::Interrupted, TEXT("Result=Idle"), /*bStopMovement=*/false);
		}
		return;
	}
	if (Distance <= GetDefault<UAIAgentSettings>()->FollowResumeDistance)
	{
		if (FollowState != EFollowState::Standing)
		{
			StandFollow(Serial, EFollowState::Standing, FString::Printf(TEXT("Distance=%.0f"), Distance), /*bStopMovement=*/false);
		}
		return;
	}
	if (World->GetTimeSeconds() >= FollowRetryAtSeconds)
	{
		StartFollowMove(Serial, *PlayerPawn, Distance);
	}
}

void UAIAgentActionComponent::StartFollowMove(uint32 Serial, APawn& PlayerPawn, double Distance)
{
	using namespace AgentWingman::ActionComponentPrivate;

	AAIController* Controller = GetAIController();
	UWorld* World = GetWorld();
	const APawn* Pawn = Controller ? Controller->GetPawn() : nullptr;
	const AgentWingman::Queue::FStep* Step = Queue.IsCurrentStep(Serial) ? Queue.GetCurrentStep() : nullptr;
	if (!Pawn || !World || !Step)
	{
		return;
	}

	// 갈 수 없는데 BT를 껐다 켜기를 반복하면(FightWhileMoving 0) 그동안 싸우지 못한다. 길을 먼저 본다.
	const FAIMoveRequest MoveRequest = MakeMoveRequest(PlayerPawn);
	const float ApproachMaxGap = GetAllowedGoalGap(&PlayerPawn);
	FPathFindingQuery Query;
	FNavPathSharedPtr Path;
	FString BlockedDetail;
	if (Controller->BuildPathfindingQuery(MoveRequest, Query))
	{
		Controller->FindPathForMoveRequest(MoveRequest, Query, Path);
	}
	if (!Path.IsValid() || Path->GetPathPoints().IsEmpty())
	{
		BlockedDetail = TEXT("Reason=NoPath");
	}
	else
	{
		const FVector PathEnd = Path->GetPathPoints().Last().Location;
		const double GoalGap = FVector::Dist(PathEnd, GetNavLocation(PlayerPawn));
		if (Path->IsPartial() && GoalGap > ApproachMaxGap)
		{
			BlockedDetail = FString::Printf(TEXT("Reason=Unreachable GoalGap=%.0f"), GoalGap);
		}
		// 부분 경로의 끝에 이미 와 있다. 도착 반경 안쪽이면 이동이 바로 끝나 섰다 갔다를 반복한다.
		else if (Path->IsPartial() && (Distance - GoalGap < FollowMinProgress
			|| FVector::Dist(PathEnd, GetNavLocation(*Pawn)) < GetDefault<UAIAgentSettings>()->MoveAcceptanceRadius + FollowMinProgress))
		{
			BlockedDetail = FString::Printf(TEXT("Reason=NoCloser GoalGap=%.0f"), GoalGap);
		}
	}
	if (!BlockedDetail.IsEmpty())
	{
		ScheduleFollowRetry();
		if (FollowState != EFollowState::Blocked)
		{
			StandFollow(Serial, EFollowState::Blocked, BlockedDetail, /*bStopMovement=*/false);
		}
		return;
	}

	World->GetTimerManager().ClearTimer(HoldStartTimerHandle);
	PrepareBehaviorTree(Queue.GetRequestId(), *Step);
	ClearFocusForStep(*Controller);
	Controller->bAllowStrafe = false;

	// 반환값을 먼저 본다(ExecuteMoveStep과 같은 이유).
	ExpectedMoveId = FAIRequestID();
	const FPathFollowingRequestResult MoveResult = Controller->MoveTo(MoveRequest);
	if (MoveResult.Code != EPathFollowingRequestResult::RequestSuccessful)
	{
		ScheduleFollowRetry();
		StandFollow(Serial, EFollowState::Interrupted, FString::Printf(TEXT("Result=%s"), DescribeRequestCode(MoveResult.Code)), /*bStopMovement=*/false);
		return;
	}
	ExpectedMoveId = MoveResult.MoveId;
	FollowState = EFollowState::Moving;
	UE_LOG(LogAgentWingman, Log, TEXT("Follow %d moving: Distance=%.0f"), Queue.GetRequestId(), Distance);
	OnStepActivity.ExecuteIfBound(Queue.GetRequestId(), *Step, Queue.GetStepNumber(), Queue.GetStepCount(), AgentWingman::Queue::EStepPhase::FollowMoving);
}

void UAIAgentActionComponent::HandleFollowMoveFinished(const FPathFollowingResult& Result)
{
	using namespace AgentWingman::ActionComponentPrivate;

	const AAIController* Controller = GetAIController();
	const APawn* Pawn = Controller ? Controller->GetPawn() : nullptr;
	const APawn* PlayerPawn = FollowPawn.Get();
	const uint32 Serial = Queue.GetCurrentSerial();
	if (!Result.IsSuccess() || !Pawn || !PlayerPawn)
	{
		ScheduleFollowRetry();
		StandFollow(Serial, EFollowState::Interrupted, TEXT("Result=") + DescribePathResult(Result), /*bStopMovement=*/false);
		return;
	}
	const double Distance = FVector::Dist(GetNavLocation(*Pawn), GetNavLocation(*PlayerPawn));
	if (Distance > GetDefault<UAIAgentSettings>()->FollowResumeDistance)
	{
		// 부분 경로의 끝에 섰다. 곧바로 다시 출발하지 않는다.
		ScheduleFollowRetry();
	}
	StandFollow(Serial, EFollowState::Standing, FString::Printf(TEXT("Distance=%.0f"), Distance), /*bStopMovement=*/false);
}

void UAIAgentActionComponent::StandFollow(uint32 Serial, EFollowState NewState, const FString& Detail, bool bStopMovement)
{
	const AgentWingman::Queue::FStep* Step = Queue.IsCurrentStep(Serial) ? Queue.GetCurrentStep() : nullptr;
	AAIController* Controller = GetAIController();
	UWorld* World = GetWorld();
	if (!Step || !Controller || !World)
	{
		return;
	}

	ExpectedMoveId = FAIRequestID();
	if (bStopMovement)
	{
		Controller->StopMovement();
	}

	const TCHAR* StateName = TEXT("standing");
	switch (NewState)
	{
	case EFollowState::Blocked: StateName = TEXT("blocked"); break;
	case EFollowState::Interrupted: StateName = TEXT("interrupted"); break;
	case EFollowState::PlayerDead: StateName = TEXT("waiting for respawn"); break;
	default: break;
	}
	FollowState = NewState;
	UE_LOG(LogAgentWingman, Log, TEXT("Follow %d %s%s%s"), Queue.GetRequestId(), StateName, Detail.IsEmpty() ? TEXT("") : TEXT(": "), *Detail);
	OnStepActivity.ExecuteIfBound(Queue.GetRequestId(), *Step, Queue.GetStepNumber(), Queue.GetStepCount(), AgentWingman::Queue::EStepPhase::FollowStanding);

	// 이동 완료 콜백 안에서 RestartLogic을 부르지 않는다.
	if (bBehaviorTreeStoppedByExecutor && !HoldStartTimerHandle.IsValid())
	{
		HoldStartTimerHandle = World->GetTimerManager().SetTimerForNextTick(FTimerDelegate::CreateUObject(this, &ThisClass::StartHoldBehaviorTree, Serial));
	}
}

void UAIAgentActionComponent::ScheduleFollowRetry()
{
	if (const UWorld* World = GetWorld())
	{
		FollowRetryAtSeconds = World->GetTimeSeconds() + GetDefault<UAIAgentSettings>()->FollowRetrySeconds;
	}
}

void UAIAgentActionComponent::FinishStep(uint32 Serial, const FString& StepResult, bool bStopMovement)
{
	using namespace AgentWingman::Queue;

	if (!Queue.IsCurrentStep(Serial))
	{
		return;
	}

	CloseRunningStep(StepResult, bStopMovement);

	switch (Queue.FinishStep(Serial, StepResult))
	{
	case EAfterStep::HasNext:
		// 이동 완료 콜백 안에서 다음 이동을 걸지 않는다. BT는 그대로 두고 다음 단계가 맞춘다.
		if (UWorld* World = GetWorld())
		{
			NextStepTimerHandle = World->GetTimerManager().SetTimerForNextTick(FTimerDelegate::CreateUObject(this, &ThisClass::StartNextStep));
		}
		break;

	case EAfterStep::Finished:
		CloseQueue(StepResult, EBTAfterQueue::Restore);
		break;

	case EAfterStep::Ignored:
		break;
	}
}

void UAIAgentActionComponent::AbortQueue(AgentWingman::Queue::EQueueResult Result, const FString& Reason, EBTAfterQueue BTAfterQueue,
	bool bStopMovement)
{
	if (!Queue.IsActive())
	{
		return;
	}

	// 단계 사이(다음 틱 대기)면 진행 중 이동이 없어 정리할 단계도 없다.
	if (Queue.IsStepRunning())
	{
		CloseRunningStep(Reason, bStopMovement);
	}
	Queue.Abort(Result);
	CloseQueue(Reason, BTAfterQueue);
}

void UAIAgentActionComponent::AbortQueueForPawnLoss()
{
	using namespace AgentWingman::Queue;

	// PIE 종료 때 폰의 EndPlay가 먼저 오면 빙의 해제가 컨트롤러 EndPlay보다 앞선다(Pawn.cpp:556~562).
	const UWorld* World = GetWorld();
	if (!World || World->bIsTearingDown)
	{
		AbortQueue(EQueueResult::Cancelled, TEXT("Cancelled"), EBTAfterQueue::KeepStopped, /*bStopMovement=*/false);
		return;
	}
	AbortQueue(EQueueResult::Failed, TEXT("PawnLost"), EBTAfterQueue::SkipRestore, /*bStopMovement=*/true);
}

void UAIAgentActionComponent::CloseRunningStep(const FString& StepResult, bool bStopMovement)
{
	const AgentWingman::Queue::FStep* Step = Queue.GetCurrentStep();
	if (!Step)
	{
		return;
	}

	// 1) ID 무효화. 이 뒤의 StopMovement가 이전 ID로 동기 Aborted를 보내도 걸러진다.
	StopApproach();
	ApproachDeadlineSeconds = -1.0;

	const double EndMs = (FPlatformTime::Seconds() - CommandSeconds) * 1000.0;

	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(TargetWatchTimerHandle);
		World->GetTimerManager().ClearTimer(StepTimeoutTimerHandle);
		World->GetTimerManager().ClearTimer(HoldStartTimerHandle);
		World->GetTimerManager().ClearTimer(HoldTimerHandle);
		World->GetTimerManager().ClearTimer(AimTimerHandle);
		World->GetTimerManager().ClearTimer(FollowTimerHandle);
	}
	FollowState = EFollowState::None;
	FollowPawn.Reset();

	// 2) 이동 정지
	AAIController* Controller = GetAIController();
	if (bStopMovement && Controller)
	{
		Controller->StopMovement();
	}

	// 3) 조준 포커스 해제. 동료가 죽으면 BT 복귀(StartBehaviorTreeLogic)를 타지 않으므로 여기서 지워야 한다.
	if (Controller)
	{
		Controller->ClearFocus(ExecutorFocusPriority);
	}

	// 4) 결과 로그와 측정 줄
	const int32 RequestId = Queue.GetRequestId();
	const int32 StepNumber = Queue.GetStepNumber();
	UE_LOG(LogAgentWingman, Log, TEXT("Step %d/%d finished: Result=%s"), RequestId, StepNumber, *StepResult);

	AppendMoveMetrics(StepResult, EndMs);

	AgentWingman::Metrics::FStepEntry StepEntry;
	StepEntry.RequestId = RequestId;
	StepEntry.StepNumber = StepNumber;
	StepEntry.Action = Step->Action;
	StepEntry.StepStartMs = StepStartMs;
	StepEntry.StepEndMs = EndMs;
	StepEntry.Result = StepResult;
	AgentWingman::Metrics::AppendStep(StepEntry);
}

void UAIAgentActionComponent::AppendMoveMetrics(const FString& MoveResult, double EndMs)
{
	const AgentWingman::Queue::FStep* Step = Queue.GetCurrentStep();
	if (!Step || MoveStartMs < 0.0)
	{
		return;
	}

	AgentWingman::Metrics::FMoveEntry MoveEntry;
	MoveEntry.RequestId = Queue.GetRequestId();
	MoveEntry.TargetId = Step->TargetId;
	MoveEntry.MoveStartMs = MoveStartMs;
	MoveEntry.MoveEndMs = EndMs;
	MoveEntry.Result = MoveResult;
	AgentWingman::Metrics::AppendMove(MoveEntry);
	MoveStartMs = -1.0;
}

void UAIAgentActionComponent::CloseQueue(const FString& Reason, EBTAfterQueue BTAfterQueue)
{
	const int32 RequestId = Queue.GetRequestId();
	const AgentWingman::Queue::EQueueResult Result = Queue.GetResult();
	UWorld* World = GetWorld();

	if (World)
	{
		World->GetTimerManager().ClearTimer(NextStepTimerHandle);
	}
	UE_LOG(LogAgentWingman, Log, TEXT("Queue %d finished: Result=%s Step=%d"), RequestId, AgentWingman::Queue::LexToString(Result), Queue.GetStepNumber());

	UnbindPawnDeath();

	switch (BTAfterQueue)
	{
	case EBTAfterQueue::Restore:
		// 마지막 단계가 CastAbility가 아니면 BT가 이미 돌고 있다.
		if (!bBehaviorTreeStoppedByExecutor)
		{
			break;
		}
		// 완료 콜백 안에서 RestartLogic을 부르면 BT가 그 자리에서 새 MoveTo를 낼 수 있다. 다음 틱으로 미룬다.
		RestoreRequestId = RequestId;
		if (World)
		{
			RestoreTimerHandle = World->GetTimerManager().SetTimerForNextTick(FTimerDelegate::CreateUObject(this, &ThisClass::RestartBehaviorTree));
		}
		break;

	case EBTAfterQueue::KeepStopped:
		break;

	case EBTAfterQueue::SkipRestore:
		RestoreRequestId = RequestId;
		SkipBehaviorTreeRestore(*Reason);
		break;
	}

	OnQueueFinished.ExecuteIfBound(RequestId, Result, Reason);
}

void UAIAgentActionComponent::HandleMoveRequestFinished(FAIRequestID RequestID, const FPathFollowingResult& Result)
{
	// 정확히 같은 ID만(IsEquivalent는 AnyRequest(0)도 같다고 본다).
	if (!Queue.IsStepRunning() || !ExpectedMoveId.IsValid() || RequestID.GetID() != ExpectedMoveId.GetID())
	{
		return;
	}

	// 같은 OnDeathStarted 방송의 앞선 구독자가 이동을 중단시키면 HandleWingmanDeathStarted보다 Aborted가 먼저 온다(PIE 확인).
	// DeathState는 방송 전에 바뀌므로 여기서 사망으로 판정할 수 있다.
	const AAIController* Controller = GetAIController();
	const APawn* Pawn = Controller ? Controller->GetPawn() : nullptr;
	if (Pawn && !AgentWingman::ActionComponentPrivate::IsPawnAlive(Pawn))
	{
		AbortQueue(AgentWingman::Queue::EQueueResult::WingmanDied, TEXT("WingmanDied"), EBTAfterQueue::SkipRestore, /*bStopMovement=*/false);
		return;
	}

	if (bApproaching)
	{
		// 다 왔거나 끊겼다. 단계는 끝나지 않는다. TickApproach가 던질 수 있는지 보고, 아니면 다시 출발한다.
		ExpectedMoveId = FAIRequestID();
		ApproachRetryAtSeconds = GetWorld()->GetTimeSeconds() + AgentWingman::ActionComponentPrivate::ApproachRetrySeconds;
		UE_LOG(LogAgentWingman, Log, TEXT("Approach %d waiting: Result=%s"), Queue.GetRequestId(), *AgentWingman::ActionComponentPrivate::DescribePathResult(Result));
		return;
	}

	if (AgentWingman::Queue::IsFollowStep(*Queue.GetCurrentStep()))
	{
		// 따라다니기는 도착해도, 이동이 끊겨도 단계가 끝나지 않는다.
		HandleFollowMoveFinished(Result);
		return;
	}

	FString StepResult = AgentWingman::ActionComponentPrivate::DescribePathResult(Result);

	// 부분 경로의 끝에 닿아도 Success로 온다. 오는 동안 플레이어가 닿을 수 없는 곳으로 갔을 수 있으니 실제 거리를 본다.
	const AActor* Target = Queue.GetCurrentStep()->Target.Get();
	const float AllowedGoalGap = AgentWingman::ActionComponentPrivate::GetAllowedGoalGap(Target);
	const UPathFollowingComponent* PathFollowing = Controller ? Controller->GetPathFollowingComponent() : nullptr;
	// DidMoveReachGoal: 완전한 경로로 끝났으면 true(부분 경로면 false, PathFollowingComponent.cpp:602). 콜백 전에 정해진다.
	if (Result.IsSuccess() && Pawn && AllowedGoalGap > 0.f && PathFollowing && !PathFollowing->DidMoveReachGoal())
	{
		// 길의 끝에서 도착 반경만큼 못 미쳐 멈추므로 그만큼 더 허용한다.
		const double Distance = FVector::Dist(AgentWingman::ActionComponentPrivate::GetNavLocation(*Pawn), AgentWingman::ActionComponentPrivate::GetNavLocation(*Target));
		if (Distance > AllowedGoalGap + GetDefault<UAIAgentSettings>()->MoveAcceptanceRadius)
		{
			UE_LOG(LogAgentWingman, Log, TEXT("Move %d ended short: Distance=%.0f"), Queue.GetRequestId(), Distance);
			StepResult = TEXT("Failed:Unreachable");
		}
	}

	FinishMove(Queue.GetCurrentSerial(), StepResult);
}

void UAIAgentActionComponent::HandleStepTimeout(uint32 Serial)
{
	FinishStep(Serial, TEXT("Timeout"), /*bStopMovement=*/true);
}

void UAIAgentActionComponent::TickTargetWatch()
{
	const AgentWingman::Queue::FStep* Step = Queue.IsStepRunning() ? Queue.GetCurrentStep() : nullptr;
	if (!Step)
	{
		return;
	}

	const AAIController* Controller = GetAIController();
	if (!Controller || !Controller->GetPawn())
	{
		AbortQueueForPawnLoss();
		return;
	}

	// 목표가 사라지거나 죽어도 완료 콜백이 오지 않는다.
	if (!AgentWingman::Queue::IsStepTargetUsable(*Step))
	{
		FinishStep(Queue.GetCurrentSerial(), TEXT("TargetLost"), /*bStopMovement=*/true);
	}
}

void UAIAgentActionComponent::HandleWingmanDeathStarted(AActor* OwningActor)
{
	// 사망 시작이 빙의 변경보다 먼저 온다. 큐가 진행 중이면(단계 사이 포함) 끝내고 BT는 되살리지 않는다.
	if (Queue.IsActive())
	{
		AbortQueue(AgentWingman::Queue::EQueueResult::WingmanDied, TEXT("WingmanDied"), EBTAfterQueue::SkipRestore, /*bStopMovement=*/true);
		return;
	}

	// 큐는 끝났고 BT 복귀만 다음 틱에 남아 있으면 복귀를 포기한다.
	// CloseQueue가 구독을 풀었어도, 방송 도중이면 복사된 호출 목록으로 여기에 온다(ScriptDelegates.h:1438).
	if (RestoreTimerHandle.IsValid())
	{
		SkipBehaviorTreeRestore(TEXT("WingmanDied"));
	}
	UnbindPawnDeath();
}

void UAIAgentActionComponent::HandlePossessedPawnChanged(APawn* OldPawn, APawn* NewPawn)
{
	// 사망으로 이미 끝났으면 큐가 진행 중이 아니라 여기로 오지 않는다(중복 판정 방지).
	if (Queue.IsActive())
	{
		AbortQueueForPawnLoss();
	}

	if (RestoreTimerHandle.IsValid())
	{
		SkipBehaviorTreeRestore(TEXT("PawnLost"));
	}

	// 새 폰이 오면 봇 BP가 StartLogic을 한다. 실행기가 멈춰 둔 상태 표시는 지운다.
	bBehaviorTreeStoppedByExecutor = false;
	UnbindPawnDeath();

	if (NewPawn)
	{
		// ASC는 PlayerState에 있어 리스폰 뒤에도 남는다. 없을 때만 준다.
		EnsureGrenadeAbility();
		WatchBehaviorTreeStart();
	}
	else
	{
		StopBehaviorTreeWatch();
	}
}

UAbilitySystemComponent* UAIAgentActionComponent::GetWingmanAbilitySystem() const
{
	const AAIController* Controller = GetAIController();
	return Controller ? UAbilitySystemGlobals::GetAbilitySystemComponentFromActor(Controller->PlayerState) : nullptr;
}

void UAIAgentActionComponent::EnsureGrenadeAbility()
{
	if (!HasAuthority())
	{
		return;
	}
	UAbilitySystemComponent* AbilitySystem = GetWingmanAbilitySystem();
	if (!AbilitySystem)
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("Grenade ability not granted: Reason=NoAbilitySystem"));
		return;
	}
	if (AbilitySystem->FindAbilitySpecFromClass(UGA_AgentGrenade::StaticClass()))
	{
		UE_LOG(LogAgentWingman, Log, TEXT("Grenade ability kept: Pawn=%s"), *GetNameSafe(GetAIController()->GetPawn()));
		return;
	}

	const UAIAgentSettings* Settings = GetDefault<UAIAgentSettings>();
	UObject* Projectile = Settings->GrenadeProjectileClass.LoadSynchronous();
	UObject* Cooldown = Settings->GrenadeCooldownEffect.LoadSynchronous();
	UObject* Montage = Settings->GrenadeThrowMontage.LoadSynchronous();
	if (!Projectile || !Cooldown || !Montage)
	{
		UE_LOG(LogAgentWingman, Error, TEXT("Grenade ability not granted: Reason=AssetLoadFailed Projectile=%s Cooldown=%s Montage=%s"),
			*GetNameSafe(Projectile), *GetNameSafe(Cooldown), *GetNameSafe(Montage));
		return;
	}
	GrenadeAssets = { Projectile, Cooldown, Montage };

	AbilitySystem->GiveAbility(FGameplayAbilitySpec(UGA_AgentGrenade::StaticClass(), 1, INDEX_NONE, this));
	UE_LOG(LogAgentWingman, Log, TEXT("Grenade ability granted: Pawn=%s"), *GetNameSafe(GetAIController()->GetPawn()));
}

void UAIAgentActionComponent::RemoveGrenadeAbility()
{
	UAbilitySystemComponent* AbilitySystem = GetWingmanAbilitySystem();
	const FGameplayAbilitySpec* Spec = HasAuthority() && AbilitySystem ? AbilitySystem->FindAbilitySpecFromClass(UGA_AgentGrenade::StaticClass()) : nullptr;
	if (Spec)
	{
		const FGameplayAbilitySpecHandle SpecHandle = Spec->Handle;
		AbilitySystem->ClearAbility(SpecHandle);
	}
	GrenadeAssets.Reset();
}

bool UAIAgentActionComponent::CheckGrenadeReady(FString& OutReason) const
{
	const AAIController* Controller = GetAIController();
	const APawn* Pawn = HasAuthority() && Controller ? Controller->GetPawn() : nullptr;
	if (!AgentWingman::ActionComponentPrivate::IsPawnAlive(Pawn))
	{
		OutReason = Pawn ? TEXT("WingmanDead") : TEXT("NoWingmanPawn");
		return false;
	}

	const UAbilitySystemComponent* AbilitySystem = GetWingmanAbilitySystem();
	const FGameplayAbilitySpec* Spec = AbilitySystem ? AbilitySystem->FindAbilitySpecFromClass(UGA_AgentGrenade::StaticClass()) : nullptr;
	if (!Spec || !Spec->Ability || !AbilitySystem->AbilityActorInfo.IsValid())
	{
		OutReason = TEXT("NoGrenadeAbility");
		return false;
	}

	const float Remaining = Spec->Ability->GetCooldownTimeRemaining(AbilitySystem->AbilityActorInfo.Get());
	if (Remaining > 0.f)
	{
		OutReason = FString::Printf(TEXT("Cooldown(%.1fs)"), Remaining);
		return false;
	}
	return true;
}

bool UAIAgentActionComponent::PlanGrenade(const AActor* Target, AgentWingman::Grenade::FThrow& OutThrow, FString& OutReason, bool bLog) const
{
	const AAIController* Controller = GetAIController();
	const APawn* Pawn = Controller ? Controller->GetPawn() : nullptr;
	if (!AgentWingman::ActionComponentPrivate::IsPawnAlive(Pawn))
	{
		OutReason = Pawn ? TEXT("WingmanDead") : TEXT("NoWingmanPawn");
		return false;
	}
	if (!AgentWingman::WorldContext::IsActorUsableTarget(Target))
	{
		OutReason = TEXT("TargetLost");
		return false;
	}
	return AgentWingman::Grenade::FindThrow(*Pawn, *Target, OutThrow, OutReason, bLog);
}

bool UAIAgentActionComponent::ThrowGrenade(const AgentWingman::Grenade::FThrow& Throw, FString& OutReason)
{
	UAbilitySystemComponent* AbilitySystem = GetWingmanAbilitySystem();
	const FGameplayAbilitySpec* Spec = HasAuthority() && AbilitySystem ? AbilitySystem->FindAbilitySpecFromClass(UGA_AgentGrenade::StaticClass()) : nullptr;
	if (!Spec || !AbilitySystem->AbilityActorInfo.IsValid())
	{
		OutReason = TEXT("NoGrenadeAbility");
		return false;
	}
	const FGameplayAbilitySpecHandle SpecHandle = Spec->Handle;

	// 종료·실패 콜백은 발동 호출 안에서 온다. 먼저 묶고, 호출이 끝나면 바로 푼다.
	bool bEnded = false;
	bool bCancelled = false;
	FGameplayTagContainer FailureTags;
	const FDelegateHandle EndedHandle = AbilitySystem->OnAbilityEnded.AddLambda([&bEnded, &bCancelled, SpecHandle](const FAbilityEndedData& Data)
	{
		if (Data.AbilitySpecHandle == SpecHandle)
		{
			bEnded = true;
			bCancelled = Data.bWasCancelled;
		}
	});
	const FDelegateHandle FailedHandle = AbilitySystem->AbilityFailedCallbacks.AddLambda([&FailureTags](const UGameplayAbility* Ability, const FGameplayTagContainer& Tags)
	{
		if (Ability && Ability->IsA<UGA_AgentGrenade>())
		{
			FailureTags.AppendTags(Tags);
		}
	});

	FAIAgentGrenadeTargetData* LaunchData = new FAIAgentGrenadeTargetData();
	LaunchData->LaunchVelocity = Throw.LaunchVelocity;
	LaunchData->TargetPoint = Throw.TargetPoint;
	FGameplayEventData Event;
	Event.Instigator = AbilitySystem->GetAvatarActor();
	Event.TargetData.Add(LaunchData); // 소유권은 핸들로 넘어간다

	const bool bActivated = AbilitySystem->TriggerAbilityFromGameplayEvent(SpecHandle, AbilitySystem->AbilityActorInfo.Get(), FGameplayTag(), &Event, *AbilitySystem);
	AbilitySystem->OnAbilityEnded.Remove(EndedHandle);
	AbilitySystem->AbilityFailedCallbacks.Remove(FailedHandle);

	if (!bActivated)
	{
		OutReason = TEXT("ActivateFailed:") + (FailureTags.IsEmpty() ? FString(TEXT("None")) : FailureTags.ToStringSimple());
		return false;
	}
	if (!bEnded || bCancelled)
	{
		OutReason = bEnded ? TEXT("Cancelled") : TEXT("NotFinished");
		return false;
	}
	return true;
}

void UAIAgentActionComponent::BindPawnDeath(APawn* Pawn)
{
	ULyraHealthComponent* Health = ULyraHealthComponent::FindHealthComponent(Pawn);
	if (Health == BoundHealthComponent.Get())
	{
		return;
	}

	UnbindPawnDeath();
	if (Health)
	{
		Health->OnDeathStarted.AddDynamic(this, &ThisClass::HandleWingmanDeathStarted);
		BoundHealthComponent = Health;
	}
}

void UAIAgentActionComponent::UnbindPawnDeath()
{
	if (ULyraHealthComponent* Health = BoundHealthComponent.Get())
	{
		Health->OnDeathStarted.RemoveDynamic(this, &ThisClass::HandleWingmanDeathStarted);
	}
	BoundHealthComponent.Reset();
}

void UAIAgentActionComponent::PrepareBehaviorTree(int32 RequestId, const AgentWingman::Queue::FStep& Step, bool bForApproach)
{
	const bool bCasting = !bForApproach && Step.Action.Equals(AgentWingman::WorldContext::CastAbilityAction, ESearchCase::CaseSensitive);
	if (bCasting || !CVarAgentWingmanFightWhileMoving.GetValueOnGameThread())
	{
		if (!bBehaviorTreeStoppedByExecutor)
		{
			StopBehaviorTree(RequestId);
		}
		return;
	}

	// 투척을 마쳤거나, 투척 도중 새 명령으로 바뀌어 멈춰 있을 때만 켠다. 도는 BT를 다시 시작하면 사격이 끊긴다.
	AAIController* Controller = GetAIController();
	if (bBehaviorTreeStoppedByExecutor && Controller && AgentWingman::ActionComponentPrivate::IsPawnAlive(Controller->GetPawn()))
	{
		UE_LOG(LogAgentWingman, Log, TEXT("Wingman BT resumed for %s (Queue %d)"), *Step.Action, RequestId);
		StartBehaviorTreeLogic(*Controller);
	}
}

void UAIAgentActionComponent::ClearFocusForStep(AAIController& Controller)
{
	// BT가 돌고 있으면 Gameplay 포커스는 BT의 것이다. BTS_SetFocus는 가지가 켜질 때만 걸어서, 여기서 지우면 다시 켜질 때까지 조준을 잃는다.
	if (bBehaviorTreeStoppedByExecutor)
	{
		Controller.ClearFocus(EAIFocusPriority::Gameplay);
	}
	Controller.ClearFocus(ExecutorFocusPriority);
}

void UAIAgentActionComponent::StopBehaviorTree(int32 RequestId)
{
	AAIController* Controller = GetAIController();
	if (!Controller)
	{
		return;
	}

	StopBehaviorTreeWatch();

	// PauseLogic은 쓰지 않는다(진행 중 이동과 포커스가 남는다).
	if (UBrainComponent* Brain = Controller->GetBrainComponent())
	{
		Brain->StopLogic(AgentWingman::ActionComponentPrivate::StopLogicReason);
	}
	Controller->StopMovement();
	Controller->ClearFocus(EAIFocusPriority::Gameplay);
	bBehaviorTreeStoppedByExecutor = true;

	UE_LOG(LogAgentWingman, Log, TEXT("Wingman BT stopped (Queue %d) Brain=%s"), RequestId, *GetNameSafe(Controller->GetBrainComponent()));
}

void UAIAgentActionComponent::RestartBehaviorTree()
{
	RestoreTimerHandle.Invalidate();
	const int32 RequestId = RestoreRequestId;

	// 한 틱 사이에 새 큐가 시작됐으면 그쪽이 BT를 쥐고 있다.
	if (Queue.IsActive())
	{
		return;
	}

	AAIController* Controller = GetAIController();
	if (!Controller || !AgentWingman::ActionComponentPrivate::IsPawnAlive(Controller->GetPawn()))
	{
		// 죽은 폰에 RestartLogic을 부르지 않는다.
		SkipBehaviorTreeRestore(TEXT("WingmanDead"));
		return;
	}

	UE_LOG(LogAgentWingman, Log, TEXT("Wingman BT restarted (Queue %d)"), RequestId);
	StartBehaviorTreeLogic(*Controller);
}

void UAIAgentActionComponent::StartBehaviorTreeLogic(AAIController& Controller)
{
	Controller.StopMovement();
	Controller.ClearFocus(EAIFocusPriority::Gameplay);
	Controller.ClearFocus(ExecutorFocusPriority);
	if (UBrainComponent* Brain = Controller.GetBrainComponent())
	{
		Brain->RestartLogic();
	}
	bBehaviorTreeStoppedByExecutor = false;
	WatchBehaviorTreeStart();
}

void UAIAgentActionComponent::WatchBehaviorTreeStart()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	BehaviorTreeWatchStartSeconds = World->GetTimeSeconds();
	World->GetTimerManager().SetTimer(BehaviorTreeWatchTimerHandle, FTimerDelegate::CreateUObject(this, &ThisClass::TickBehaviorTreeWatch),
		AgentWingman::ActionComponentPrivate::BehaviorTreeWatchIntervalSeconds, true);
	// 대개 이미 돌고 있다. 그러면 여기서 바로 남기고 타이머를 끈다.
	TickBehaviorTreeWatch();
}

void UAIAgentActionComponent::TickBehaviorTreeWatch()
{
	const AAIController* Controller = GetAIController();
	const UWorld* World = GetWorld();
	if (!Controller || !World || !AgentWingman::ActionComponentPrivate::IsPawnAlive(Controller->GetPawn()))
	{
		// 죽었거나 폰이 없으면 봇 BP가 BT를 멈춘다. 다음 빙의 때 다시 본다.
		StopBehaviorTreeWatch();
		return;
	}

	// 멈춘 동안에는 GetRootTree가 비어 있다(BehaviorTreeComponent.h:583~586). 중단을 기다리는 동안에는 남아 있을 수 있어 IsRunning도 본다.
	const UBehaviorTreeComponent* BehaviorTreeComponent = Cast<UBehaviorTreeComponent>(Controller->GetBrainComponent());
	const UBehaviorTree* RootTree = BehaviorTreeComponent && BehaviorTreeComponent->IsRunning() ? BehaviorTreeComponent->GetRootTree() : nullptr;
	if (RootTree)
	{
		UE_LOG(LogAgentWingman, Log, TEXT("Wingman BT: %s"), *GetNameSafe(RootTree));

		const FSoftObjectPath ExpectedPath = GetDefault<UAIAgentSettings>()->DefenseBehaviorTree.ToSoftObjectPath();
		if (!ExpectedPath.IsNull() && FSoftObjectPath(RootTree) != ExpectedPath)
		{
			UE_LOG(LogAgentWingman, Warning, TEXT("Wingman BT is not the defense BT: %s (expected %s). Check BTAsset of the wingman controller BP."),
				*GetPathNameSafe(RootTree), *ExpectedPath.ToString());
		}
		StopBehaviorTreeWatch();
		return;
	}

	if (World->GetTimeSeconds() - BehaviorTreeWatchStartSeconds > AgentWingman::ActionComponentPrivate::BehaviorTreeWatchTimeoutSeconds)
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("Wingman BT is not running after %.0fs: Brain=%s"),
			AgentWingman::ActionComponentPrivate::BehaviorTreeWatchTimeoutSeconds, *GetNameSafe(Controller->GetBrainComponent()));
		StopBehaviorTreeWatch();
	}
}

void UAIAgentActionComponent::StopBehaviorTreeWatch()
{
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(BehaviorTreeWatchTimerHandle);
	}
}

void UAIAgentActionComponent::SkipBehaviorTreeRestore(const TCHAR* Reason)
{
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(RestoreTimerHandle);
	}
	RestoreTimerHandle.Invalidate();

	// 봇 BP가 사망·빙의 해제 때 StopLogic, 빙의 때 StartLogic을 한다. 실행기 상태만 지운다.
	bBehaviorTreeStoppedByExecutor = false;
	UE_LOG(LogAgentWingman, Log, TEXT("Wingman BT restart skipped (Queue %d): Reason=%s"), RestoreRequestId, Reason);
}
