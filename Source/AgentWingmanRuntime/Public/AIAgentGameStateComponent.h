// AgentWingman 경험 한정 GameState 컴포넌트(M2.1).
// LAS_AgentWingman의 GameFeatureAction_AddComponents(서버)로 GameState에 붙는다. 바닐라 경험에는 붙지 않는다.
// 경험 로드 뒤 권한 쪽에서만: 내비메시 런타임 재빌드(M2 결정), 동료 1명 스폰·플레이어 팀 배정.
// M2.2: 요청 상태(진행 중 요청)를 서브시스템에서 옮겨 왔다. 명령마다 최소 월드 컨텍스트를 만들고,
// 결과 계획의 대상 ID를 그 컨텍스트로 검증한 뒤 동료 컨트롤러의 UAIAgentActionComponent에 넘긴다.
// M3.1: 계획 전체를 검증해 큐로 넘기고, 큐가 실패로 끝나면 이유를 화면에 띄운다.
// M3.7: 명령·단계·실패를 동료 PlayerState의 UAIAgentStatusComponent에 적는다(머리 위 표시).

#pragma once

#include "Components/GameStateComponent.h"
#include "AIAgentActionQueue.h"
#include "AIAgentProviderTypes.h"
#include "AIAgentStatusComponent.h"
#include "AIAgentWorldContext.h"
#include "AIAgentGameStateComponent.generated.h"

class AAIController;
class AController;
class ANavigationData;
class ARecastNavMesh;
class UAIAgentStatusComponent;
class UAIAgentSubsystem;
class ULyraExperienceDefinition;
struct FAIAgentProviderRequest;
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

	/**
	 * 명령이 아닌 말(잡담)을 처리한다(M3.14). 행동 도구 없이 묻고, 무엇이 돌아와도 대답만 쓴다. 진행 중인 큐는 건드리지 않는다.
	 * @return 요청 ID. 꺼져 있거나 간격 제한에 걸리면 0.
	 */
	int32 SubmitChat(const FString& Text, AController* RequestingController);

	/** 잡담 간격 제한(ChatMinIntervalSeconds)에 걸려 있는지. */
	bool IsChatTooSoon() const;

	int32 GetPendingCommandCount() const { return PendingCommands.Num(); }

	/** 지금 맵의 거점 수. 거점 번호는 1부터 이 수까지다(M3.13). */
	int32 GetControlPointCount() const;

#if !(UE_BUILD_SHIPPING || UE_BUILD_TEST)
	/** 시험용: 거점·동료·적의 컨텍스트 ID를 화면에 그린다/끈다(콘솔 AgentWingman.Debug.ShowTargets). 권한 쪽 전용. */
	void ToggleDebugTargets();

	/**
	 * 시험용: submit_plan 인자와 같은 JSON을 계획으로 넣는다(콘솔 AgentWingman.Debug.Plan). 권한 쪽 전용.
	 * 공급자만 건너뛰고 구조 검증(파서)·대상 검증·실행은 LLM 계획과 같은 길이다.
	 */
	void SubmitDebugPlan(const FString& PlanJson, AController* RequestingController);

	/** 시험용: 가장 최근 명령의 컨텍스트에서 ID를 찾아 그 Lyra 캐릭터를 자멸시킨다(콘솔 AgentWingman.Debug.KillTarget). 권한 쪽 전용. */
	void KillDebugTarget(const FString& TargetId);

	/**
	 * 시험용: 가장 최근 명령의 컨텍스트에서 ID를 찾아 동료가 바로 수류탄을 던진다(콘솔 AgentWingman.Debug.ThrowGrenade). 권한 쪽 전용.
	 * 큐를 거치지 않고 돌아서지도 않는다(조준은 M3.4). 실패 이유는 로그와 화면에 남긴다.
	 */
	void ThrowDebugGrenade(const FString& TargetId);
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
		bool bChat = false;
		/** 이 요청을 만들 때의 ID -> 액터 맵. 계획의 대상 검증에 그대로 쓴다. */
		TArray<AgentWingman::WorldContext::FEntry> ContextEntries;
		/** 명령 접수 시각(FPlatformTime::Seconds). 측정 기준(M2.3). */
		double ReceivedSeconds = 0.0;
		/** 응답을 기다리는 공급자 이름(M3.6 출처 표시). 요청이 시작된 뒤에 채운다. */
		FString Provider;
	};

	/**
	 * 명령 접수 공통 부분: 요청 ID를 받고, 즉시 반응을 띄우고, 컨텍스트와 요청을 만든다.
	 * @return 서브시스템. 권한이 없거나 서브시스템이 없으면 nullptr(로그는 찍었다).
	 */
	UAIAgentSubsystem* PrepareCommand(const FString& CommandText, const AController* RequestingController, int32& OutRequestId,
		FPendingCommand& OutPending, FAIAgentProviderRequest& OutRequest);

	/** P1·W1·CP_1~3·E1~3. 동료 폰이 없으면 거리 없음. */
	TArray<AgentWingman::WorldContext::FEntry> BuildWorldContext(const AController* RequestingController);
	/** 동료와 다른 팀의 살아 있는 폰을 Origin에서 가까운 순으로 최대 3명. */
	TArray<AActor*> FindNearestEnemies(const AActor& Origin) const;

	void HandleRequestComplete(const FAIAgentProviderResult& Result);
	/** 응답을 기다리는 명령을 모두 버린다. 이미 보낸 요청의 답은 서브시스템이 늦은 응답으로 버린다. */
	void CancelPendingCommands();
	/** 결과(공급자·규칙·즉시 실패)를 화면에 알리고, 계획이면 실행한다. */
	void ProcessResult(const FAIAgentProviderResult& Result, const FPendingCommand& Command);
	/** 잡담의 결과. 계획이 와도 실행하지 않는다. */
	void ProcessChatResult(const FAIAgentProviderResult& Result, const FPendingCommand& Command);
	/** 공급자에 보내고 결과를 기다린다. */
	void SendRequest(UAIAgentSubsystem& Subsystem, int32 RequestId, const FAIAgentProviderRequest& Request, FPendingCommand&& Pending);
	void ExecutePlan(int32 RequestId, const FAIAgentPlan& Plan, const FPendingCommand& Command, const FAIAgentCommandSource& Source);

	/** 실행기의 큐가 끝났을 때. 실패·동료 사망이면 이유를 화면에 띄운다(교체·월드 종료는 띄우지 않는다). */
	void HandleQueueFinished(int32 RequestId, AgentWingman::Queue::EQueueResult Result, const FString& Reason);

	/** 실행기의 단계가 하는 일이 바뀌었을 때. */
	void HandleStepActivity(int32 RequestId, const AgentWingman::Queue::FStep& Step, int32 StepNumber, int32 StepCount, AgentWingman::Queue::EStepPhase Phase);

	/** 동료 PlayerState의 상태 컴포넌트. 없으면 nullptr. */
	UAIAgentStatusComponent* GetWingmanStatus() const;
	/** 응답을 기다리는 명령 중 가장 새것을 상태에 적는다. PendingCommands가 바뀔 때마다 부른다. */
	void UpdateThinkingStatus();
	/** 실패·거절 이유를 화면 글자와 머리 위 상태에 함께 띄운다. */
	void ReportProblem(const FString& CommandText, const FAIAgentCommandSource& Source, const FString& Reason);

	/** 지금(또는 마지막에) 실행기에 넘긴 명령의 원문. 단계 알림이 StartPlan 안에서 오므로 넘기기 전에 적는다. */
	FString ExecutingCommandText;
	FAIAgentCommandSource ExecutingSource;

	/** 마지막으로 계획을 시작한 요청 ID. 이보다 오래된 계획은 실행하지 않는다(Superseded, M2.3). */
	int32 LastPlanRequestId = 0;
	/** 마지막으로 실패 이유를 띄운 요청 ID. 시작하자마자 실패한 계획의 Reply를 띄우지 않으려고 둔다. */
	int32 LastFailedPlanRequestId = 0;
	FString LastFailedPlanReason;

	TMap<int32, FPendingCommand> PendingCommands;
	/** 마지막으로 잡담을 보낸 시각(FPlatformTime::Seconds). 0이면 아직 없음. */
	double LastChatSeconds = 0.0;
	/** 최근에 나눈 잡담(오래된 것부터). 대답한 것만 넣고, 이 컴포넌트와 함께 사라진다. */
	TArray<FAIAgentChatTurn> ChatMemory;
	/** 설정 ChatMemoryTurns보다 오래된 잡담을 버린다. */
	void TrimChatMemory();
	/** 거점 번호 매핑 로그는 한 번만. */
	bool bLoggedControlPointMapping = false;

#if !(UE_BUILD_SHIPPING || UE_BUILD_TEST)
	/** 한 프레임 분량을 그리고 다음 틱을 다시 예약한다. */
	void DrawDebugTargets();
	bool bShowDebugTargets = false;
	/** 가장 최근 명령의 컨텍스트(KillDebugTarget·ThrowDebugGrenade용). */
	TArray<AgentWingman::WorldContext::FEntry> LastContextEntries;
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
