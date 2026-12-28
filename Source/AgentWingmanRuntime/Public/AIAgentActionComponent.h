// AgentWingman Action 컴포넌트(실행기). GameFeatureAction_AddComponents로 동료 컨트롤러(B_AI_Controller_AgentWingman)에만 붙는다(M2.1).
// M3.1: 계획 하나를 큐 하나로 받아 단계를 차례로 실행한다. 권한 쪽에서만.
// M3.2: HoldPosition. 대상이 있으면 먼저 그 자리로 이동하고, 자리를 잡으면 방어 BT가 돌게 한다. 마지막 단계고 시간이 없으면 Holding으로 큐가 끝나고,
// 시간이 있으면 그동안 BT를 켜 둔다. 그래서 큐가 진행 중이어도 BT가 돌 수 있다(bBehaviorTreeStoppedByExecutor로 구분).
// 상태 전이는 AgentWingman::Queue::FActionQueue(순수 로직), 여기서는 이동·타이머·BT·사망 감지를 맡는다.
// 단계가 실패하거나 최대 시간을 넘기면 남은 단계를 버린다. 다음 단계는 항상 다음 틱에 시작한다(완료 콜백 안에서 새 이동을 걸지 않는다).
// M3.11: 이동하면서도 방어 BT를 켜 두어 보이는 적을 쏜다(BT에 이동 노드가 없어 이동과 부딪히지 않는다). CastAbility에서만 멈추고 다음 단계 전에 켠다.
// AgentWingman.FightWhileMoving 0이면 전처럼 큐를 시작할 때 멈추고, 지키거나 서 있을 때와 큐가 끝난 다음 틱에 켠다. 이동은 strafe를 끈다.
// 목표에 실제로 닿아야 하지만(부분 경로 끔), 플레이어에게 갈 때는 PlayerApproachMaxGap 안의 갈 수 있는 곳까지 오면 성공이다.
// MoveTo는 반환값을 먼저 보고, 이전 이동의 콜백은 ID로 거른다. 이동 중에는 목표가 살아 있는지 감시한다.
// M3.3: 수류탄. 동료 PlayerState의 ASC에 UGA_AgentGrenade를 주고 거둔다. 쿨다운 조회·발사 계산·발동을 따로 둔다.
// M3.4: CastAbility 단계. 이동 정지 -> 쿨다운 -> 대상 쪽으로 돌아서기(매 틱 확인) -> 발사 계산 -> 발동. 던지면 성공이고 명중은 기다리지 않는다.
// M3.8: FollowTarget 단계. 스스로 끝나지 않고 새 명령·사망까지 진행 중으로 남는다. 멀어지면 이동하고, 다 오면 선다.
// 길이 없거나 이동이 끊기거나 플레이어가 죽어 있으면 서서 기다리다 다시 해 본다.
// M3.15: 멀거나 길이 막혀 던질 수 없으면 GrenadeApproachSeconds 동안 대상에게 다가가며 0.25초마다 다시 잰다. 그동안 BT를 켜 두어 보이는 적을 쏘고,
// 던질 수 있으면 멈춰 다시 조준한다. 시간이 다 되면 마지막 이유(OutOfRange·PathBlocked)로 끝난다.
// 조준용 포커스는 CloseRunningStep이 지운다. 동료가 죽으면 BT 복귀 코드를 타지 않으므로 여기서 지우지 않으면 리스폰 뒤에도 옛 대상을 본다.
// 동료의 사망은 OnDeathStarted로 먼저 알고, 죽은 뒤에는 RestartLogic을 부르지 않는다.

#pragma once

#include "Components/ControllerComponent.h"
#include "AIAgentActionQueue.h"
#include "AITypes.h"
#include "AIAgentActionComponent.generated.h"

class AAIController;
class APawn;
class UAbilitySystemComponent;
class ULyraHealthComponent;
struct FPathFollowingResult;

namespace AgentWingman::Grenade
{
	struct FThrow;
}

/** 큐 종료 알림: 요청 ID, 큐 결과, 마지막 단계의 결과(이유. 예: "Timeout", "Failed:Blocked"). StartPlan 호출 안에서 올 수도 있다. */
DECLARE_DELEGATE_ThreeParams(FAIAgentQueueFinishedDelegate, int32 /*RequestId*/, AgentWingman::Queue::EQueueResult /*Result*/, const FString& /*Reason*/);

/** 단계가 하는 일이 바뀜(M3.7 상태 표시): 요청 ID, 단계, 단계 번호(1부터), 전체 수, 하는 일. StartPlan 호출 안에서 올 수도 있다. */
DECLARE_DELEGATE_FiveParams(FAIAgentStepActivityDelegate, int32 /*RequestId*/, const AgentWingman::Queue::FStep& /*Step*/, int32 /*StepNumber*/, int32 /*StepCount*/, AgentWingman::Queue::EStepPhase /*Phase*/);

UCLASS(Blueprintable, meta=(BlueprintSpawnableComponent))
class UAIAgentActionComponent : public UControllerComponent
{
	GENERATED_BODY()

public:
	UAIAgentActionComponent(const FObjectInitializer& ObjectInitializer);

	/**
	 * 실행 전 검증을 통과한 계획을 시작한다(GameState 컴포넌트가 부른다). 진행 중인 큐는 Replaced로 끝내고 바꾼다.
	 * @param CommandReceivedSeconds 명령 접수 시각(FPlatformTime::Seconds). 측정 줄의 기준.
	 * @return 큐를 시작했으면(첫 단계의 즉시 성공·실패 포함) true. 동료 폰이 없거나 죽었으면 false와 OutReason이고, 진행 중인 큐는 그대로다.
	 */
	bool StartPlan(int32 RequestId, TArray<AgentWingman::Queue::FStep> Steps, double CommandReceivedSeconds, FString& OutReason);

	/** 큐가 진행 중인지(단계 사이 포함). */
	bool IsQueueActive() const { return Queue.IsActive(); }

	/** 큐가 끝날 때마다 부른다(Replaced·Cancelled 포함). */
	FAIAgentQueueFinishedDelegate OnQueueFinished;

	/** 단계를 시작할 때, 이동을 마치고 지키기 시작할 때, 따라가다 출발하거나 설 때 부른다. */
	FAIAgentStepActivityDelegate OnStepActivity;

	// 수류탄(M3.3) ------------------------------------------------------------
	// 쓰는 순서: CheckGrenadeReady -> 조준(CastAbility 단계) -> PlanGrenade -> ThrowGrenade. 앞의 둘은 아무것도 바꾸지 않는다.

	/** 지금 던질 수 있는지. 아니면 OutReason = NoWingmanPawn, WingmanDead, NoGrenadeAbility, "Cooldown(<남은 초>s)". */
	bool CheckGrenadeReady(FString& OutReason) const;

	/** 지금 위치에서 대상까지의 발사 속도를 정한다. 아니면 OutReason = TargetLost, TooClose, OutOfRange, PathBlocked(동료 폰 문제는 위와 같다). bLog가 false면 재 보기만 하고 로그를 남기지 않는다. */
	bool PlanGrenade(const AActor* Target, AgentWingman::Grenade::FThrow& OutThrow, FString& OutReason, bool bLog = true) const;

	/**
	 * 정한 값으로 어빌리티를 발동한다. 어빌리티는 이 호출 안에서 끝난다.
	 * @return 투사체를 던졌으면 true. 아니면 OutReason = "ActivateFailed:<태그>"(발동 못 함) 또는 Cancelled(커밋 전에 취소).
	 */
	bool ThrowGrenade(const AgentWingman::Grenade::FThrow& Throw, FString& OutReason);

	/** 실행기가 거는 포커스 우선순위(BT의 Gameplay와 분리). 배열은 자동으로 늘어난다(AIController.cpp:180~182). */
	static constexpr uint8 ExecutorFocusPriority = 3; // EAIFocusPriority::Gameplay(2) + 1

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	AAIController* GetAIController() const;

	/** 동료 PlayerState의 ASC. 없으면 nullptr. */
	UAbilitySystemComponent* GetWingmanAbilitySystem() const;
	/** 수류탄 에셋을 불러오고, ASC에 어빌리티가 없으면 준다. 에셋을 못 불러오면 주지 않고 오류를 남긴다. */
	void EnsureGrenadeAbility();
	void RemoveGrenadeAbility();

	/** 큐가 끝난 뒤 BT 처리. */
	enum class EBTAfterQueue : uint8
	{
		/** 다음 틱에 BT 복귀(StopMovement -> ClearFocus -> RestartLogic). */
		Restore,
		/** 곧 새 큐가 이어지거나(Replaced) 월드가 내려간다(Cancelled). BT는 멈춘 채로 둔다. */
		KeepStopped,
		/** 동료 사망·빙의 변경. RestartLogic을 부르지 않는다(봇 BP가 빙의 때 StartLogic). */
		SkipRestore,
	};

	void StartNextStep();
	/** 단계의 최대 시간을 새로 건다(제한이 없는 단계면 아무것도 하지 않는다). */
	void StartStepTimeout(uint32 Serial, const AgentWingman::Queue::FStep& Step);
	void ExecuteMoveStep(uint32 Serial, const AgentWingman::Queue::FStep& Step);
	/** 이동이 끝났을 때. HoldPosition의 선행 이동이 성공했으면 지키기를 시작하고, 아니면 단계를 끝낸다. */
	void FinishMove(uint32 Serial, const FString& MoveResult);

	/** CastAbility: 쿨다운을 보고 대상 쪽으로 돌아서기 시작한다. */
	void ExecuteCastStep(uint32 Serial, const AgentWingman::Queue::FStep& Step);
	/** 대상에 포커스를 걸고 조준 확인을 시작한다. */
	void BeginAim(uint32 Serial, AAIController& Controller, const FString& TargetId, AActor& Target);
	void ScheduleAimTick(uint32 Serial);
	/** 대상이 살아 있는지, 다 돌아섰는지 매 틱 본다. 다 돌아섰으면 던지고 단계를 끝낸다. 멀거나 막혀 있으면 다가간다. */
	void TickAim(uint32 Serial);

	/** 던질 수 있는 곳까지 대상에게 다가가기 시작한다. @return 꺼져 있거나(GrenadeApproachSeconds 0) 시간이 다 됐으면 false. */
	bool StartApproach(uint32 Serial, const FString& Reason);
	void MoveForApproach(const AgentWingman::Queue::FStep& Step);
	/** 짧은 간격으로 던질 수 있는지 다시 잰다. 되면 멈춰 조준하고, 시간이 다 되면 단계를 끝낸다. */
	void TickApproach(uint32 Serial);
	/** 다가가기 상태만 지운다(이동 ID 무효화 포함). 이동은 부르는 쪽이 멈춘다. */
	void StopApproach();

	/** 자리를 잡았다(HoldPosition). 이동 타이머를 끄고, 시간이 있으면 BT를 켜고 기다린다. */
	void BeginHold(uint32 Serial, const FString& MoveResult);
	void StartHoldBehaviorTree(uint32 Serial);
	void HandleHoldFinished(uint32 Serial);

	// FollowTarget(M3.8) ------------------------------------------------------
	enum class EFollowState : uint8
	{
		None,
		Moving,
		/** 충분히 가까워 서 있다. */
		Standing,
		/** 갈 수 있는 길이 없다. FollowRetrySeconds마다 다시 찾는다. */
		Blocked,
		/** 이동이 끊겼다(텔레포트 등). FollowRetrySeconds 뒤 다시 출발한다. */
		Interrupted,
		/** 플레이어가 죽어 리스폰을 기다린다. */
		PlayerDead,
	};
	void ExecuteFollowStep(uint32 Serial, const AgentWingman::Queue::FStep& Step);
	/** 짧은 간격으로 플레이어와의 거리·생사를 보고 출발하거나 선다. */
	void TickFollow(uint32 Serial);
	/** 길을 먼저 찾아 보고, 갈 만하면 출발한다. */
	void StartFollowMove(uint32 Serial, APawn& PlayerPawn, double Distance);
	void HandleFollowMoveFinished(const FPathFollowingResult& Result);
	/** 선 상태(Moving 말고)로 바꾸고, BT가 멈춰 있으면 다음 틱에 켠다. */
	void StandFollow(uint32 Serial, EFollowState NewState, const FString& Detail, bool bStopMovement);
	void ScheduleFollowRetry();

	/** 진행 중 단계를 끝내고 다음 단계를 예약하거나 큐를 끝낸다. 지금 단계의 일련번호가 아니면 무시한다. */
	void FinishStep(uint32 Serial, const FString& StepResult, bool bStopMovement);
	/** 큐를 바깥 이유(교체·사망·빙의 변경·월드 종료)로 끝낸다. 단계 사이여도 된다. */
	void AbortQueue(AgentWingman::Queue::EQueueResult Result, const FString& Reason, EBTAfterQueue BTAfterQueue, bool bStopMovement);
	/** 이동을 걸었던 단계면 move 측정 줄을 한 번만 남긴다. */
	void AppendMoveMetrics(const FString& MoveResult, double EndMs);
	/** 단계 정리. 순서: 이동 ID 무효화 -> 타이머 해제 -> (bStopMovement면) StopMovement -> 조준 포커스 해제 -> 결과 로그·측정. */
	void CloseRunningStep(const FString& StepResult, bool bStopMovement);
	/** 큐 상태가 끝난 뒤의 정리: 결과 로그 -> 사망 구독 해제 -> BT 처리 -> 알림. */
	void CloseQueue(const FString& Reason, EBTAfterQueue BTAfterQueue);
	/** 빙의 폰이 사라졌을 때. 월드가 내려가는 중이면 Cancelled, 아니면 PawnLost. */
	void AbortQueueForPawnLoss();

	void HandleMoveRequestFinished(FAIRequestID RequestID, const FPathFollowingResult& Result);
	void HandleStepTimeout(uint32 Serial);
	void TickTargetWatch();

	UFUNCTION()
	void HandleWingmanDeathStarted(AActor* OwningActor);

	UFUNCTION()
	void HandlePossessedPawnChanged(APawn* OldPawn, APawn* NewPawn);

	void BindPawnDeath(APawn* Pawn);
	void UnbindPawnDeath();

	/** 이 단계 동안 BT가 돌아야 하면 켜고, 아니면 멈춘다. 이미 그 상태면 아무것도 하지 않는다. 켤 때 StopMovement를 부르므로 이동을 걸기 전에 부른다.
	 * @param bForApproach 던지러 다가가는 중이면 true: CastAbility라도 이동 단계처럼 다룬다. */
	void PrepareBehaviorTree(int32 RequestId, const AgentWingman::Queue::FStep& Step, bool bForApproach = false);
	/** 조준용 포커스를 지운다. BT가 멈춰 있으면 남은 Gameplay 포커스도 지운다. */
	void ClearFocusForStep(AAIController& Controller);
	void StopBehaviorTree(int32 RequestId);
	void RestartBehaviorTree();
	/** StopMovement -> ClearFocus -> RestartLogic. 폰이 살아 있을 때만 부른다. */
	void StartBehaviorTreeLogic(AAIController& Controller);
	/** BT가 돌기 시작하면 이름을 한 번 남긴다. 아직이면 짧은 간격으로 다시 보고, 끝내 안 돌면 경고한다. */
	void WatchBehaviorTreeStart();
	void TickBehaviorTreeWatch();
	void StopBehaviorTreeWatch();
	/** 사망·빙의 변경으로 복귀를 포기할 때: 예약 취소 + 로그. */
	void SkipBehaviorTreeRestore(const TCHAR* Reason);

	/** 불러온 수류탄 에셋(투사체·쿨다운 클래스, 몽타주). 설정은 소프트 참조라 여기서 잡아 두지 않으면 GC로 내려갈 수 있다. */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UObject>> GrenadeAssets;

	// 큐와 진행 중 단계 ------------------------------------------------------
	AgentWingman::Queue::FActionQueue Queue;
	/** MoveTo가 RequestSuccessful을 돌려준 뒤에만 유효. 그 밖에는 Invalid라 호출 중 동기 콜백을 거른다. */
	FAIRequestID ExpectedMoveId; // 기본값 = InvalidRequestID
	/** 측정용: 명령 접수 시각과, 접수부터 단계 시작·MoveTo 반환까지(ms). 이동을 걸지 못한 단계는 MoveStartMs가 음수. */
	double CommandSeconds = 0.0;
	double StepStartMs = -1.0;
	double MoveStartMs = -1.0;
	FTimerHandle NextStepTimerHandle;
	FTimerHandle StepTimeoutTimerHandle;
	FTimerHandle TargetWatchTimerHandle;
	/** 자리를 잡은 뒤 다음 틱의 BT 켜기(시간을 정한 HoldPosition, FollowTarget)와 지키는 시간. */
	FTimerHandle HoldStartTimerHandle;
	FTimerHandle HoldTimerHandle;
	/** CastAbility: 다음 조준 확인과 조준을 시작한 월드 시각. */
	FTimerHandle AimTimerHandle;
	double AimStartSeconds = 0.0;
	/** 다가가서 던지기: 확인 타이머, 다가가는 중인지, 포기할 월드 시각(아직 다가간 적이 없으면 음수), 다시 출발해 볼 월드 시각. */
	FTimerHandle ApproachTimerHandle;
	bool bApproaching = false;
	double ApproachDeadlineSeconds = -1.0;
	double ApproachRetryAtSeconds = 0.0;
	/** FollowTarget: 거리 확인 타이머, 상태, 지금 따라가는 폰(리스폰하면 바뀐다), 다시 해 볼 월드 시각. */
	FTimerHandle FollowTimerHandle;
	EFollowState FollowState = EFollowState::None;
	TWeakObjectPtr<APawn> FollowPawn;
	double FollowRetryAtSeconds = 0.0;

	// BT 상태 ----------------------------------------------------------------
	/** 실행기가 BT를 멈춰 둔 상태(복귀 전). */
	bool bBehaviorTreeStoppedByExecutor = false;
	FTimerHandle RestoreTimerHandle;
	int32 RestoreRequestId = 0;
	FTimerHandle BehaviorTreeWatchTimerHandle;
	double BehaviorTreeWatchStartSeconds = 0.0;

	// 바인딩 -----------------------------------------------------------------
	FDelegateHandle MoveFinishedHandle;
	TWeakObjectPtr<ULyraHealthComponent> BoundHealthComponent;
	bool bPossessedPawnChangedBound = false;
};
