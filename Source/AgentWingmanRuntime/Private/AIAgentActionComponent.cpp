#include "AIAgentActionComponent.h"

#include "AIAgentMetrics.h"
#include "AIAgentSettings.h"
#include "AIAgentWorldContext.h"
#include "AIController.h"
#include "AgentWingmanLog.h"
#include "BrainComponent.h"
#include "Character/LyraHealthComponent.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "Navigation/PathFollowingComponent.h"
#include "TimerManager.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(AIAgentActionComponent)

namespace AgentWingman::ActionComponentPrivate
{
	/** 이동 중 목표 감시 주기(액터 목표가 사라지거나 죽어도 완료 콜백이 오지 않는다). */
	constexpr float TargetWatchIntervalSeconds = 0.25f;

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
}

void UAIAgentActionComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (bMoveActive)
	{
		// 월드가 내려가는 중이라 StopMovement·BT 복귀는 하지 않는다.
		FinishMove(TEXT("Cancelled"), EBTAfterMove::KeepStopped, /*bStopMovement=*/false);
	}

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

bool UAIAgentActionComponent::ExecuteMove(int32 RequestId, AActor* Target, const FString& TargetId, double CommandReceivedSeconds,
	FString& OutReason)
{
	using namespace AgentWingman::ActionComponentPrivate;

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

	// 이동 중 새 계획: 이전 이동을 먼저 끝낸다. FinishMove가 ID를 무효화한 뒤 StopMovement를 부르므로
	// 그 안에서 동기로 오는 이전 ID의 Aborted는 걸러진다. BT는 멈춘 채로 둔다.
	if (bMoveActive)
	{
		FinishMove(TEXT("Replaced"), EBTAfterMove::KeepStopped, /*bStopMovement=*/true);
	}

	// 이전 이동의 BT 복귀가 다음 틱에 예약돼 있으면 취소한다(BT는 아직 멈춰 있다).
	World->GetTimerManager().ClearTimer(RestoreTimerHandle);

	// 정지: StopLogic -> StopMovement -> ClearFocus. 이미 실행기가 멈춰 둔 상태면 다시 멈추지 않는다.
	if (!bBehaviorTreeStoppedByExecutor)
	{
		StopBehaviorTree(RequestId);
	}
	else
	{
		Controller->StopMovement();
	}
	Controller->ClearFocus(EAIFocusPriority::Gameplay);
	Controller->ClearFocus(ExecutorFocusPriority);

	// 이동 방향을 보게: 컨트롤러 bAllowStrafe는 RequestMove 뒤에야 갱신되므로 먼저 끈다.
	Controller->bAllowStrafe = false;

	BindPawnDeath(Pawn);

	bMoveActive = true;
	ExpectedMoveId = FAIRequestID();
	ActiveRequestId = RequestId;
	ActiveTargetId = TargetId;
	ActiveTarget = Target;
	ActiveCommandSeconds = CommandReceivedSeconds;
	ActiveMoveStartMs = -1.0;

	FAIMoveRequest MoveRequest(Target);
	MoveRequest.SetUsePathfinding(true);
	MoveRequest.SetAllowPartialPath(false); // 도달 불가 목표가 Success로 오지 않게
	MoveRequest.SetCanStrafe(false);
	MoveRequest.SetAcceptanceRadius(GetDefault<UAIAgentSettings>()->MoveAcceptanceRadius);

	// 반환값을 먼저 본다. AlreadyAtGoal·Failed는 이 호출 안에서 완료가 방송되지만 ExpectedMoveId가 Invalid라 걸러진다.
	const FPathFollowingRequestResult MoveResult = Controller->MoveTo(MoveRequest);
	ActiveMoveStartMs = (FPlatformTime::Seconds() - ActiveCommandSeconds) * 1000.0;

	UE_LOG(LogAgentWingman, Log, TEXT("Move %d started: Target=%s Actor=%s Code=%s"),
		RequestId, *TargetId, *GetNameSafe(Target), DescribeRequestCode(MoveResult.Code));

	switch (MoveResult.Code)
	{
	case EPathFollowingRequestResult::RequestSuccessful:
		ExpectedMoveId = MoveResult.MoveId;
		World->GetTimerManager().SetTimer(TargetWatchTimerHandle, FTimerDelegate::CreateUObject(this, &ThisClass::TickTargetWatch),
			TargetWatchIntervalSeconds, true);
		break;

	case EPathFollowingRequestResult::AlreadyAtGoal:
		FinishMove(TEXT("AlreadyAtGoal"), EBTAfterMove::Restore, /*bStopMovement=*/false);
		break;

	case EPathFollowingRequestResult::Failed:
	default:
		// 경로 없음(부분 경로 끔) 포함.
		FinishMove(TEXT("Failed"), EBTAfterMove::Restore, /*bStopMovement=*/false);
		break;
	}

	return true;
}

void UAIAgentActionComponent::FinishMove(const TCHAR* Result, EBTAfterMove BTAfterMove, bool bStopMovement)
{
	if (!bMoveActive)
	{
		return;
	}

	// 1) ID 무효화. 이 뒤의 StopMovement가 이전 ID로 동기 Aborted를 보내도 걸러진다.
	ExpectedMoveId = FAIRequestID();
	bMoveActive = false;

	const int32 RequestId = ActiveRequestId;
	const FString TargetId = ActiveTargetId;

	AgentWingman::Metrics::FMoveEntry MoveEntry;
	MoveEntry.RequestId = RequestId;
	MoveEntry.TargetId = TargetId;
	MoveEntry.MoveStartMs = ActiveMoveStartMs;
	MoveEntry.MoveEndMs = (FPlatformTime::Seconds() - ActiveCommandSeconds) * 1000.0;
	MoveEntry.Result = Result;

	ActiveRequestId = 0;
	ActiveTargetId.Reset();
	ActiveTarget.Reset();

	UWorld* World = GetWorld();
	if (World)
	{
		World->GetTimerManager().ClearTimer(TargetWatchTimerHandle);
	}

	// 2) 이동 정지
	AAIController* Controller = GetAIController();
	if (bStopMovement && Controller)
	{
		Controller->StopMovement();
	}

	// 3) 결과 로그와 측정 줄
	UE_LOG(LogAgentWingman, Log, TEXT("Move %d finished: Result=%s Target=%s"), RequestId, Result, *TargetId);
	AgentWingman::Metrics::AppendMove(MoveEntry);

	UnbindPawnDeath();

	// 4) BT
	switch (BTAfterMove)
	{
	case EBTAfterMove::Restore:
		// 완료 콜백 안에서 RestartLogic을 부르면 BT가 그 자리에서 새 MoveTo를 낼 수 있다. 다음 틱으로 미룬다.
		RestoreRequestId = RequestId;
		if (World)
		{
			RestoreTimerHandle = World->GetTimerManager().SetTimerForNextTick(FTimerDelegate::CreateUObject(this, &ThisClass::RestartBehaviorTree));
		}
		break;

	case EBTAfterMove::KeepStopped:
		break;

	case EBTAfterMove::SkipRestore:
		RestoreRequestId = RequestId;
		SkipBehaviorTreeRestore(Result);
		break;
	}
}

void UAIAgentActionComponent::HandleMoveRequestFinished(FAIRequestID RequestID, const FPathFollowingResult& Result)
{
	// 정확히 같은 ID만(IsEquivalent는 AnyRequest(0)도 같다고 본다).
	if (!bMoveActive || !ExpectedMoveId.IsValid() || RequestID.GetID() != ExpectedMoveId.GetID())
	{
		return;
	}

	// 같은 OnDeathStarted 방송의 앞선 구독자가 이동을 중단시키면 HandleWingmanDeathStarted보다 Aborted가 먼저 온다(PIE 확인).
	// DeathState는 방송 전에 바뀌므로 여기서 사망으로 판정할 수 있다.
	const AAIController* Controller = GetAIController();
	const APawn* Pawn = Controller ? Controller->GetPawn() : nullptr;
	if (Pawn && !AgentWingman::ActionComponentPrivate::IsPawnAlive(Pawn))
	{
		FinishMove(TEXT("WingmanDied"), EBTAfterMove::SkipRestore, /*bStopMovement=*/false);
		return;
	}

	// 이동은 이미 끝났으므로 StopMovement는 부르지 않는다.
	const FString Description = AgentWingman::ActionComponentPrivate::DescribePathResult(Result);
	FinishMove(*Description, EBTAfterMove::Restore, /*bStopMovement=*/false);
}

void UAIAgentActionComponent::TickTargetWatch()
{
	if (!bMoveActive)
	{
		return;
	}

	const AAIController* Controller = GetAIController();
	if (!Controller || !Controller->GetPawn())
	{
		FinishMove(TEXT("PawnLost"), EBTAfterMove::SkipRestore, /*bStopMovement=*/true);
		return;
	}

	// 목표가 사라지거나 죽어도 완료 콜백이 오지 않는다.
	if (!AgentWingman::WorldContext::IsActorUsableTarget(ActiveTarget.Get()))
	{
		FinishMove(TEXT("TargetLost"), EBTAfterMove::Restore, /*bStopMovement=*/true);
	}
}

void UAIAgentActionComponent::HandleWingmanDeathStarted(AActor* OwningActor)
{
	// 사망 시작이 빙의 변경보다 먼저 온다. 이동 중이면 실패로 끝내고 BT는 되살리지 않는다.
	if (bMoveActive)
	{
		FinishMove(TEXT("WingmanDied"), EBTAfterMove::SkipRestore, /*bStopMovement=*/true);
		return;
	}

	// 이동은 끝났고 BT 복귀만 다음 틱에 남아 있으면 복귀를 포기한다.
	// FinishMove가 구독을 풀었어도, 방송 도중이면 복사된 호출 목록으로 여기에 온다(ScriptDelegates.h:1438).
	if (RestoreTimerHandle.IsValid())
	{
		SkipBehaviorTreeRestore(TEXT("WingmanDied"));
	}
	UnbindPawnDeath();
}

void UAIAgentActionComponent::HandlePossessedPawnChanged(APawn* OldPawn, APawn* NewPawn)
{
	// 사망으로 이미 끝났으면 bMoveActive가 false라 아무것도 하지 않는다(중복 판정 방지).
	if (bMoveActive)
	{
		FinishMove(TEXT("PawnLost"), EBTAfterMove::SkipRestore, /*bStopMovement=*/true);
		return;
	}

	if (RestoreTimerHandle.IsValid())
	{
		SkipBehaviorTreeRestore(TEXT("PawnLost"));
	}

	// 새 폰이 오면 봇 BP가 StartLogic을 한다. 실행기가 멈춰 둔 상태 표시는 지운다.
	bBehaviorTreeStoppedByExecutor = false;
	UnbindPawnDeath();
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

void UAIAgentActionComponent::StopBehaviorTree(int32 RequestId)
{
	AAIController* Controller = GetAIController();
	if (!Controller)
	{
		return;
	}

	// PauseLogic은 쓰지 않는다(진행 중 이동과 포커스가 남는다).
	if (UBrainComponent* Brain = Controller->GetBrainComponent())
	{
		Brain->StopLogic(AgentWingman::ActionComponentPrivate::StopLogicReason);
	}
	Controller->StopMovement();
	Controller->ClearFocus(EAIFocusPriority::Gameplay);
	bBehaviorTreeStoppedByExecutor = true;

	UE_LOG(LogAgentWingman, Log, TEXT("Wingman BT stopped (Move %d) Brain=%s"), RequestId, *GetNameSafe(Controller->GetBrainComponent()));
}

void UAIAgentActionComponent::RestartBehaviorTree()
{
	RestoreTimerHandle.Invalidate();
	const int32 RequestId = RestoreRequestId;

	// 한 틱 사이에 새 이동이 시작됐으면 그쪽이 BT를 쥐고 있다.
	if (bMoveActive)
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

	// 복귀: StopMovement -> ClearFocus -> RestartLogic
	Controller->StopMovement();
	Controller->ClearFocus(EAIFocusPriority::Gameplay);
	Controller->ClearFocus(ExecutorFocusPriority);
	if (UBrainComponent* Brain = Controller->GetBrainComponent())
	{
		Brain->RestartLogic();
	}
	bBehaviorTreeStoppedByExecutor = false;

	UE_LOG(LogAgentWingman, Log, TEXT("Wingman BT restarted (Move %d)"), RequestId);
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
	UE_LOG(LogAgentWingman, Log, TEXT("Wingman BT restart skipped (Move %d): Reason=%s"), RestoreRequestId, Reason);
}
