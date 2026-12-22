// AgentWingman Action 컴포넌트(실행기). GameFeatureAction_AddComponents로 동료 컨트롤러(B_AI_Controller_AgentWingman)에만 붙는다(M2.1).
// M2.2: MoveToTarget 하나를 실행한다(큐·다른 행동은 M3). 권한 쪽에서만.
// 이동 중에는 BT를 멈추고 끝나면 되살린다. 포커스를 비우고 strafe와 부분 경로를 끈다.
// MoveTo는 반환값을 먼저 보고, 이전 이동의 콜백은 ID로 거른다. 이동 중에는 목표가 살아 있는지 감시한다.
// 동료의 사망은 OnDeathStarted로 먼저 알고, 죽은 뒤에는 RestartLogic을 부르지 않는다.

#pragma once

#include "Components/ControllerComponent.h"
#include "AITypes.h"
#include "AIAgentActionComponent.generated.h"

class AAIController;
class APawn;
class ULyraHealthComponent;
struct FPathFollowingResult;

UCLASS(Blueprintable, meta=(BlueprintSpawnableComponent))
class UAIAgentActionComponent : public UControllerComponent
{
	GENERATED_BODY()

public:
	UAIAgentActionComponent(const FObjectInitializer& ObjectInitializer);

	/**
	 * 검증을 통과한 MoveToTarget 단계를 실행한다(GameState 컴포넌트가 부른다). 이동 중이면 이전 이동을 Replaced로 끝내고 바꾼다.
	 * @param CommandReceivedSeconds 명령 접수 시각(FPlatformTime::Seconds). 이동 측정 줄(M2.3)의 기준.
	 * @return 실행을 시작했으면(즉시 판정 포함) true. 동료 폰이 없거나 죽었으면 false와 OutReason(WingmanDead, NoAuthority 등).
	 */
	bool ExecuteMove(int32 RequestId, AActor* Target, const FString& TargetId, double CommandReceivedSeconds, FString& OutReason);

	/** 실행기 이동이 진행 중인지. */
	bool IsMoveActive() const { return bMoveActive; }

	/** 실행기가 거는 포커스 우선순위(BT의 Gameplay와 분리). 배열은 자동으로 늘어난다(AIController.cpp:180~182). */
	static constexpr uint8 ExecutorFocusPriority = 3; // EAIFocusPriority::Gameplay(2) + 1

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	AAIController* GetAIController() const;

	/** 진행 중 이동을 끝낸다. 순서: ID 무효화 -> (bStopMovement면) StopMovement -> 결과 로그 -> BT 처리. */
	enum class EBTAfterMove : uint8
	{
		/** 다음 틱에 BT 복귀(StopMovement -> ClearFocus -> RestartLogic). */
		Restore,
		/** 곧 새 이동이 이어진다. BT는 멈춘 채로 둔다(Replaced). */
		KeepStopped,
		/** 동료 사망·빙의 변경. RestartLogic을 부르지 않는다(봇 BP가 빙의 때 StartLogic). */
		SkipRestore,
	};
	void FinishMove(const TCHAR* Result, EBTAfterMove BTAfterMove, bool bStopMovement);

	void HandleMoveRequestFinished(FAIRequestID RequestID, const FPathFollowingResult& Result);
	void TickTargetWatch();

	UFUNCTION()
	void HandleWingmanDeathStarted(AActor* OwningActor);

	UFUNCTION()
	void HandlePossessedPawnChanged(APawn* OldPawn, APawn* NewPawn);

	void BindPawnDeath(APawn* Pawn);
	void UnbindPawnDeath();

	void StopBehaviorTree(int32 RequestId);
	void RestartBehaviorTree();
	/** 사망·빙의 변경으로 복귀를 포기할 때: 예약 취소 + 로그. */
	void SkipBehaviorTreeRestore(const TCHAR* Reason);

	// 진행 중 이동 ----------------------------------------------------------
	bool bMoveActive = false;
	/** MoveTo가 RequestSuccessful을 돌려준 뒤에만 유효. 그 밖에는 Invalid라 호출 중 동기 콜백을 거른다. */
	FAIRequestID ExpectedMoveId; // 기본값 = InvalidRequestID
	int32 ActiveRequestId = 0;
	FString ActiveTargetId;
	TWeakObjectPtr<AActor> ActiveTarget;
	/** 측정용(M2.3): 명령 접수 시각과, 접수부터 MoveTo 반환까지(ms). */
	double ActiveCommandSeconds = 0.0;
	double ActiveMoveStartMs = -1.0;
	FTimerHandle TargetWatchTimerHandle;

	// BT 상태 ----------------------------------------------------------------
	/** 실행기가 BT를 멈춰 둔 상태(복귀 전). */
	bool bBehaviorTreeStoppedByExecutor = false;
	FTimerHandle RestoreTimerHandle;
	int32 RestoreRequestId = 0;

	// 바인딩 -----------------------------------------------------------------
	FDelegateHandle MoveFinishedHandle;
	TWeakObjectPtr<ULyraHealthComponent> BoundHealthComponent;
	bool bPossessedPawnChangedBound = false;
};
