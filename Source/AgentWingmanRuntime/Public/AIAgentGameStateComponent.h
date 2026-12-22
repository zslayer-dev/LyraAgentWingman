// AgentWingman 경험 한정 GameState 컴포넌트(M2.1).
// LAS_AgentWingman의 GameFeatureAction_AddComponents(서버)로 GameState에 붙는다. 바닐라 경험에는 붙지 않는다.
// 경험 로드 뒤 권한 쪽에서만: 내비메시 런타임 재빌드(M2 결정), 동료 1명 스폰·플레이어 팀 배정.
// M2.2: 요청 상태(진행 중 요청)를 서브시스템에서 옮겨 왔다. 명령마다 최소 월드 컨텍스트를 만들고,
// 결과 계획의 대상 ID를 그 컨텍스트로 검증한 뒤 동료 컨트롤러의 UAIAgentActionComponent에 넘긴다.

#pragma once

#include "Components/GameStateComponent.h"
#include "AIAgentWorldContext.h"
#include "AIAgentGameStateComponent.generated.h"

class AAIController;
class AController;
class ANavigationData;
class ARecastNavMesh;
class ULyraExperienceDefinition;
struct FAIAgentProviderResult;

UCLASS(Blueprintable, meta=(BlueprintSpawnableComponent))
class UAIAgentGameStateComponent : public UGameStateComponent
{
	GENERATED_BODY()

public:
	UAIAgentGameStateComponent(const FObjectInitializer& ObjectInitializer);

	/** 스폰한 동료 컨트롤러. 없으면 nullptr. */
	AAIController* GetWingmanController() const { return WingmanController.Get(); }

	/**
	 * 자연어 명령 하나를 처리한다(권한 쪽, UAIAgentCommandComponent가 부른다). 서브시스템에서 요청 ID를 받고 컨텍스트를 만들어 보낸다.
	 * @return 요청 ID. 공급자가 시작하지 못해도 ID는 돌려준다(실패 로그는 서브시스템). 권한이 없거나 서브시스템이 없으면 0.
	 */
	int32 SubmitCommand(const FString& CommandText, AController* RequestingController);

	int32 GetPendingCommandCount() const { return PendingCommands.Num(); }

#if !(UE_BUILD_SHIPPING || UE_BUILD_TEST)
	/** 시험용: 거점·동료의 컨텍스트 ID를 화면에 그린다/끈다(콘솔 AgentWingman.Debug.ShowTargets). 권한 쪽 전용. */
	void ToggleDebugTargets();
#endif

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	void OnExperienceLoaded(const ULyraExperienceDefinition* Experience);

	// 요청 상태(M2.2) -----------------------------------------------------------
	struct FPendingCommand
	{
		FString CommandText;
		/** 이 요청을 만들 때의 ID -> 액터 맵. 계획의 대상 검증에 그대로 쓴다. */
		TArray<AgentWingman::WorldContext::FEntry> ContextEntries;
		/** 명령 접수 시각(FPlatformTime::Seconds). 측정 기준(M2.3). */
		double ReceivedSeconds = 0.0;
	};

	/** P1·W1·CP_1~3. 동료 폰이 없으면 거리 없음. */
	TArray<AgentWingman::WorldContext::FEntry> BuildWorldContext(const AController* RequestingController);

	void HandleRequestComplete(const FAIAgentProviderResult& Result);
	/** 결과(공급자·규칙·즉시 실패)를 화면에 알리고, 계획이면 실행한다. */
	void ProcessResult(const FAIAgentProviderResult& Result, const FPendingCommand& Command);
	void ExecutePlan(int32 RequestId, const FAIAgentPlan& Plan, const FPendingCommand& Command);

	/** 마지막으로 이동을 시작한 요청 ID. 이보다 오래된 계획은 실행하지 않는다(Superseded, M2.3). */
	int32 LastMoveRequestId = 0;

	TMap<int32, FPendingCommand> PendingCommands;
	/** 거점 번호 매핑 로그는 한 번만. */
	bool bLoggedControlPointMapping = false;

#if !(UE_BUILD_SHIPPING || UE_BUILD_TEST)
	/** 한 프레임 분량을 그리고 다음 틱을 다시 예약한다. */
	void DrawDebugTargets();
	bool bShowDebugTargets = false;
#endif

	// 내비메시 재빌드 ------------------------------------------------------
	enum class ENavRebuildPhase : uint8
	{
		Idle,
		WaitingRegistration,	// 재등록 요청 뒤 내비 틱이 등록·옥트리를 처리하길 기다림
		Building,				// RebuildAll 뒤 완료 델리게이트를 기다림
		Finished,
		Failed,
	};

	void StartNavRebuild();
	void TickNavRebuild();
	/** UNavigationSystemV1::OnNavigationGenerationFinishedDelegate(동적 델리게이트) 처리. */
	UFUNCTION()
	void HandleNavigationGenerationFinished(ANavigationData* NavData);
	void FinishNavRebuild(bool bSuccess, const TCHAR* Reason);
	void UnbindNavGenerationFinished();

	ENavRebuildPhase NavRebuildPhase = ENavRebuildPhase::Idle;
	TWeakObjectPtr<ARecastNavMesh> RebuildingNavMesh;
	FTimerHandle NavRebuildTimerHandle;
	double NavRebuildPhaseStartSeconds = 0.0;
	bool bNavGenerationFinishedBound = false;

	// 동료 스폰 --------------------------------------------------------------
	void SpawnWingman();
	/** 팀을 정해 넣는다. 플레이어 팀을 못 찾으면 false. */
	bool TryAssignWingmanTeam(bool bLogFailure);
	void RetryAssignWingmanTeam();
	void LogWingmanSpawned() const;

	TWeakObjectPtr<AAIController> WingmanController;
};
