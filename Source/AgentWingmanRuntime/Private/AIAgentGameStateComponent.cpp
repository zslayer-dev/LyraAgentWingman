#include "AIAgentGameStateComponent.h"

#include "AIAgentActionComponent.h"
#include "AIAgentGrenadeThrow.h"
#include "AIAgentMetrics.h"
#include "AIAgentPlanParser.h"
#include "AIAgentProviderTypes.h"
#include "AIAgentRules.h"
#include "AIAgentSettings.h"
#include "AIAgentSpeechComponent.h"
#include "AIAgentSpeechText.h"
#include "AIAgentStatusComponent.h"
#include "AIAgentSubsystem.h"
#include "AIAgentTintComponent.h"
#include "AIAgentVoiceComponent.h"
#include "AIController.h"
#include "AgentWingmanLog.h"
#include "Character/LyraCharacter.h"
#include "Character/LyraHealthComponent.h"
#include "Character/LyraPawnExtensionComponent.h"
#include "DrawDebugHelpers.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "GameModes/LyraExperienceDefinition.h"
#include "GameModes/LyraExperienceManagerComponent.h"
#include "GameModes/LyraGameMode.h"
#include "HAL/IConsoleManager.h"
#include "NavMesh/RecastNavMesh.h"
#include "NavigationSystem.h"
#include "Teams/LyraTeamSubsystem.h"
#include "TimerManager.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(AIAgentGameStateComponent)

static TAutoConsoleVariable<bool> CVarAgentWingmanNavRebuild(
	TEXT("AgentWingman.NavRebuild"),
	true,
	TEXT("1이면 경험 로드 뒤 비어 있는 RecastNavMesh를 런타임에 한 번 다시 빌드한다(5.8 에디터가 저장 내비메시를 버리는 문제, M2.1)."));

namespace AgentWingman::GameStateComponentPrivate
{
	// 재등록·옥트리 확보를 기다리는 상한. 내비 틱 한두 번이면 끝나야 한다.
	constexpr double RegistrationTimeoutSeconds = 10.0;
	// 비동기 빌드 완료를 기다리는 상한. 넘으면 경고만 남긴다.
	constexpr double BuildTimeoutSeconds = 120.0;
	constexpr float PollIntervalSeconds = 0.1f;

	const TCHAR* WingmanName = TEXT("Wingman");

	// 화면 글자(M2.3). M3.14부터 화면 아래 가운데에 내 음성과 함께 보인다. 몸짓은 M8.
	constexpr float AckDisplaySeconds = 3.f;
	constexpr float ReplyDisplaySeconds = 6.f;
	constexpr int32 MaxDisplayLength = 200;

	/**
	 * 동료의 말을 이 PC의 플레이어 화면에 띄운다. 명령한 플레이어에게만 보내는 것은 M6(RPC).
	 * @param Reason 실패 이유 코드. 비어 있지 않으면 실패로 보이고, 코드는 로그에만 적는다.
	 */
	void ShowOnScreen(const UWorld* World, const FString& Text, float Seconds, const FString& Reason = FString())
	{
		FString Line = Text.Left(MaxDisplayLength);
		Line.ReplaceInline(TEXT("\r"), TEXT(" "));
		Line.ReplaceInline(TEXT("\n"), TEXT(" "));
		if (UAIAgentVoiceComponent* Voice = UAIAgentVoiceComponent::FindLocal(World))
		{
			Voice->ShowWingmanText(Line, Seconds, !Reason.IsEmpty());
		}
		UE_LOG(LogAgentWingman, Log, TEXT("Screen text: %s%s"), *Line, Reason.IsEmpty() ? TEXT("") : *(TEXT(" Reason=") + Reason));
	}

	void ShowReply(const UWorld* World, const FString& Reply)
	{
		if (!Reply.TrimStartAndEnd().IsEmpty())
		{
			ShowOnScreen(World, Reply, ReplyDisplaySeconds);
		}
	}

	void ShowProblem(const UWorld* World, const FString& Reason)
	{
		// 소리로 하는 말과 같게 보인다. 소리로는 하지 않는 실패(쓰러짐 등)는 머리 위 표시의 말로 채운다.
		FString Text = AgentWingman::Speech::MakeSpokenProblem(Reason);
		if (Text.IsEmpty())
		{
			const FString Description = AgentWingman::Status::DescribeReason(Reason);
			Text = Description == Reason ? TEXT("그건 안 되겠어.") : FString::Printf(TEXT("그건 안 되겠어. (%s)"), *Description);
		}
		ShowOnScreen(World, Text, ReplyDisplaySeconds, Reason);
	}

	/** 명령에 대한 즉시 답만 소리로도 낸다. 실행 도중에 나중에 온 실패는 화면에만 띄운다. */
	void Speak(const UWorld* World, int32 RequestId, const FString& Text, double ReceivedSeconds)
	{
		if (UAIAgentSpeechComponent* Speech = UAIAgentSpeechComponent::FindLocal(World))
		{
			Speech->Say(RequestId, Text, ReceivedSeconds);
		}
	}
}

UAIAgentGameStateComponent::UAIAgentGameStateComponent(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
}

void UAIAgentGameStateComponent::BeginPlay()
{
	Super::BeginPlay();

	// Lyra 봇 생성 컴포넌트와 같은 방식으로 경험 로드를 기다린다(LyraBotCreationComponent.cpp:21~29).
	AGameStateBase* GameState = GetGameStateChecked<AGameStateBase>();
	ULyraExperienceManagerComponent* ExperienceComponent = GameState->FindComponentByClass<ULyraExperienceManagerComponent>();
	if (!ExperienceComponent)
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("AIAgentGameStateComponent: no LyraExperienceManagerComponent on %s"), *GetNameSafe(GameState));
		return;
	}

	ExperienceComponent->CallOrRegister_OnExperienceLoaded_LowPriority(
		FOnLyraExperienceLoaded::FDelegate::CreateUObject(this, &ThisClass::OnExperienceLoaded));
}

void UAIAgentGameStateComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	// 자기 요청을 취소한다. HTTP는 서브시스템 Deinitialize의 CancelAll이 끊는다.
	CancelPendingCommands();

	UnbindNavGenerationFinished();

	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearAllTimersForObject(this);
	}

	Super::EndPlay(EndPlayReason);
}

void UAIAgentGameStateComponent::CancelPendingCommands()
{
	UGameInstance* GameInstance = GetWorld() ? GetWorld()->GetGameInstance() : nullptr;
	UAIAgentSubsystem* Subsystem = GameInstance ? GameInstance->GetSubsystem<UAIAgentSubsystem>() : nullptr;
	for (const TPair<int32, FPendingCommand>& Pair : PendingCommands)
	{
		if (Subsystem)
		{
			Subsystem->CancelRequest(Pair.Key);
		}
		UE_LOG(LogAgentWingman, Log, TEXT("Request %d cancelled"), Pair.Key);
	}
	PendingCommands.Reset();
}

void UAIAgentGameStateComponent::OnExperienceLoaded(const ULyraExperienceDefinition* Experience)
{
	if (!HasAuthority())
	{
		return;
	}

	UE_LOG(LogAgentWingman, Log, TEXT("AIAgentGameStateComponent: experience loaded (%s), server setup start"), *GetNameSafe(Experience));

	StartNavRebuild();

	// 경험 로드 콜백 안에서 바로 스폰하지 않고 다음 틱에 한다.
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().SetTimerForNextTick(FTimerDelegate::CreateUObject(this, &ThisClass::SpawnWingman));
	}
}

// ---------------------------------------------------------------------------
// 내비메시 재빌드
// 에디터가 맵을 열 때 저장 내비메시를 버리고(RecastNavMeshGenerator.cpp:5520~5528), PIE는 그 빈 메시를 복제한다.
// 게임 월드는 Static이라 생성기가 없다. 그래서:
//   1) MarkRequiresInitialRebuild: Static이어도 생성기·옥트리를 허용(RecastNavMesh.cpp:4382, NavigationSystem.cpp:5290~5309)
//   2) UnregisterNavData + RequestRegistrationDeferred: 내비 틱이 재등록을 처리하며 옥트리를 채운다(NavigationSystem.cpp:1655~1659, 2817~2822)
//   3) RebuildAll: 생성기를 다시 만들고 비동기 빌드(NavigationData.cpp:605~626)
// ---------------------------------------------------------------------------

void UAIAgentGameStateComponent::StartNavRebuild()
{
	if (!CVarAgentWingmanNavRebuild.GetValueOnGameThread())
	{
		UE_LOG(LogAgentWingman, Log, TEXT("NavMesh rebuild skipped: AgentWingman.NavRebuild=0"));
		return;
	}

	UWorld* World = GetWorld();
	UNavigationSystemV1* NavSys = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World);
	if (!NavSys)
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("NavMesh rebuild skipped: no UNavigationSystemV1"));
		return;
	}

	ARecastNavMesh* NavMesh = nullptr;
	for (ANavigationData* NavData : NavSys->NavDataSet)
	{
		if (ARecastNavMesh* Recast = Cast<ARecastNavMesh>(NavData))
		{
			NavMesh = Recast;
			break;
		}
	}

	if (!NavMesh)
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("NavMesh rebuild skipped: no ARecastNavMesh in NavDataSet"));
		return;
	}

	// 실제로 채워진 타일이 있으면 저장 데이터가 살아 있는 것(독립 실행 -game 등, 추정). 건드리지 않는다.
	const int32 ActiveTiles = NavMesh->GetNumActiveTiles();
	if (ActiveTiles > 0)
	{
		UE_LOG(LogAgentWingman, Log, TEXT("NavMesh rebuild skipped: ActiveTiles=%d (%s)"), ActiveTiles, *GetNameSafe(NavMesh));
		return;
	}

	UE_LOG(LogAgentWingman, Log, TEXT("NavMesh rebuild start: %s ActiveTiles=0 RuntimeGeneration=%d Octree=%d"),
		*GetNameSafe(NavMesh), static_cast<int32>(NavMesh->GetRuntimeGenerationMode()), NavSys->GetNavOctree() != nullptr ? 1 : 0);

	RebuildingNavMesh = NavMesh;
	NavMesh->MarkRequiresInitialRebuild();
	NavSys->UnregisterNavData(NavMesh);
	NavSys->RequestRegistrationDeferred(*NavMesh);

	NavRebuildPhase = ENavRebuildPhase::WaitingRegistration;
	NavRebuildPhaseStartSeconds = World->GetTimeSeconds();
	World->GetTimerManager().SetTimer(NavRebuildTimerHandle, FTimerDelegate::CreateUObject(this, &ThisClass::TickNavRebuild),
		AgentWingman::GameStateComponentPrivate::PollIntervalSeconds, true);
}

void UAIAgentGameStateComponent::TickNavRebuild()
{
	using namespace AgentWingman::GameStateComponentPrivate;

	UWorld* World = GetWorld();
	UNavigationSystemV1* NavSys = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World);
	ARecastNavMesh* NavMesh = RebuildingNavMesh.Get();
	if (!World || !NavSys || !NavMesh)
	{
		FinishNavRebuild(false, TEXT("NavMeshOrNavSysGone"));
		return;
	}

	const double Elapsed = World->GetTimeSeconds() - NavRebuildPhaseStartSeconds;

	if (NavRebuildPhase == ENavRebuildPhase::WaitingRegistration)
	{
		const bool bNavMeshRegistered = NavMesh->IsRegistered() && NavSys->NavDataSet.Contains(NavMesh);
		if (!bNavMeshRegistered)
		{
			if (Elapsed > RegistrationTimeoutSeconds)
			{
				FinishNavRebuild(false, TEXT("RegistrationTimeout"));
			}
			return;
		}

		const bool bHasOctree = NavSys->GetNavOctree() != nullptr;
		UE_LOG(LogAgentWingman, Log, TEXT("NavMesh re-registered: Octree=%d (%.2fs)"), bHasOctree ? 1 : 0, Elapsed);
		if (!bHasOctree)
		{
			// 옥트리가 없으면 지오메트리를 모으지 않는다(RecastNavMeshGenerator.cpp:2118~2127). 우회를 쌓지 않고 멈춘다.
			FinishNavRebuild(false, TEXT("NoOctree"));
			return;
		}

		// 완료가 RebuildAll 안에서 바로 올 수도 있으니 먼저 묶는다.
		NavSys->OnNavigationGenerationFinishedDelegate.AddDynamic(this, &ThisClass::HandleNavigationGenerationFinished);
		bNavGenerationFinishedBound = true;

		NavRebuildPhase = ENavRebuildPhase::Building;
		NavRebuildPhaseStartSeconds = World->GetTimeSeconds();
		NavMesh->RebuildAll();
		if (NavRebuildPhase == ENavRebuildPhase::Building)
		{
			UE_LOG(LogAgentWingman, Log, TEXT("NavMesh RebuildAll requested: Generator=%d"), NavMesh->GetGenerator() != nullptr ? 1 : 0);
		}
		return;
	}

	if (NavRebuildPhase == ENavRebuildPhase::Building && Elapsed > BuildTimeoutSeconds)
	{
		FinishNavRebuild(false, TEXT("BuildTimeout"));
	}
}

void UAIAgentGameStateComponent::HandleNavigationGenerationFinished(ANavigationData* NavData)
{
	if (NavRebuildPhase != ENavRebuildPhase::Building || NavData != RebuildingNavMesh.Get())
	{
		return;
	}

	FinishNavRebuild(true, TEXT(""));
}

void UAIAgentGameStateComponent::FinishNavRebuild(bool bSuccess, const TCHAR* Reason)
{
	UnbindNavGenerationFinished();

	UWorld* World = GetWorld();
	if (World)
	{
		World->GetTimerManager().ClearTimer(NavRebuildTimerHandle);
	}

	ARecastNavMesh* NavMesh = RebuildingNavMesh.Get();
	const int32 ActiveTiles = NavMesh ? NavMesh->GetNumActiveTiles() : 0;
	const double Elapsed = World ? World->GetTimeSeconds() - NavRebuildPhaseStartSeconds : 0.0;

	if (bSuccess)
	{
		NavRebuildPhase = ENavRebuildPhase::Finished;
		UE_LOG(LogAgentWingman, Log, TEXT("NavMesh rebuild finished: ActiveTiles=%d (%.2fs)"), ActiveTiles, Elapsed);
	}
	else
	{
		NavRebuildPhase = ENavRebuildPhase::Failed;
		// 성공하면 OnNavMeshGenerationFinished가 지운다(RecastNavMesh.cpp:3169~3177). 실패 경로에서는 직접 원복한다(M2.1 사후 리뷰).
		if (NavMesh)
		{
			NavMesh->ClearRequiresInitialRebuild();
		}
		UE_LOG(LogAgentWingman, Warning, TEXT("NavMesh rebuild failed: Reason=%s ActiveTiles=%d"), Reason, ActiveTiles);
	}
}

void UAIAgentGameStateComponent::UnbindNavGenerationFinished()
{
	if (!bNavGenerationFinishedBound)
	{
		return;
	}

	bNavGenerationFinishedBound = false;
	if (UNavigationSystemV1* NavSys = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld()))
	{
		NavSys->OnNavigationGenerationFinishedDelegate.RemoveDynamic(this, &ThisClass::HandleNavigationGenerationFinished);
	}
}

// ---------------------------------------------------------------------------
// 동료 스폰: ULyraBotCreationComponent::SpawnOneBot 순서를 다시 구현(LyraBotCreationComponent.cpp:98~129)
// 차이: 컨트롤러 클래스는 UAIAgentSettings, Owner는 비움, RestartPlayer 전에 플레이어 팀으로 바꿈.
// ---------------------------------------------------------------------------

void UAIAgentGameStateComponent::SpawnWingman()
{
	if (WingmanController.IsValid())
	{
		return;
	}

	const UAIAgentSettings* Settings = GetDefault<UAIAgentSettings>();
	if (Settings->WingmanControllerClass.IsNull())
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("Wingman spawn skipped: WingmanControllerClass not set"));
		return;
	}

	UClass* ControllerClass = Settings->WingmanControllerClass.LoadSynchronous();
	if (!ControllerClass)
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("Wingman spawn skipped: cannot load %s"), *Settings->WingmanControllerClass.ToString());
		return;
	}

	ALyraGameMode* GameMode = GetGameMode<ALyraGameMode>();
	if (!GameMode)
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("Wingman spawn skipped: no ALyraGameMode"));
		return;
	}

	FActorSpawnParameters SpawnInfo;
	SpawnInfo.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	SpawnInfo.OverrideLevel = GetComponentLevel();
	SpawnInfo.ObjectFlags |= RF_Transient;
	UWorld* World = GetWorld();
	if (!World)
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("Wingman spawn skipped: no world"));
		return;
	}
	AAIController* NewController = World->SpawnActor<AAIController>(ControllerClass, FVector::ZeroVector, FRotator::ZeroRotator, SpawnInfo);
	if (!NewController)
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("Wingman spawn failed: SpawnActor returned null (%s)"), *GetNameSafe(ControllerClass));
		return;
	}

	WingmanController = NewController;

	if (NewController->PlayerState)
	{
		NewController->PlayerState->SetPlayerName(AgentWingman::GameStateComponentPrivate::WingmanName);

		// 상태는 리스폰해도 남는 PlayerState에 둔다. 폰이 생기기 전에 붙여야 첫 빙의(OnPawnSet)부터 받는다.
		UAIAgentStatusComponent* StatusComponent = NewObject<UAIAgentStatusComponent>(NewController->PlayerState, TEXT("AIAgentStatus"));
		StatusComponent->RegisterComponent();

		// 색도 같은 이유로 PlayerState에 둔다(M3.10). 리스폰한 새 폰을 따라간다.
		UAIAgentTintComponent* TintComponent = NewObject<UAIAgentTintComponent>(NewController->PlayerState, TEXT("AIAgentTint"));
		TintComponent->RegisterComponent();
	}

	// 팀 생성 컴포넌트가 여기서 자동 배정한다(OnGameModePlayerInitialized). 그 뒤에 플레이어 팀으로 바꾼다.
	GameMode->GenericPlayerInitialization(NewController);
	const bool bTeamAssigned = TryAssignWingmanTeam(/*bLogFailure=*/false);

	GameMode->RestartPlayer(NewController);

	if (APawn* Pawn = NewController->GetPawn())
	{
		if (ULyraPawnExtensionComponent* PawnExtComponent = Pawn->FindComponentByClass<ULyraPawnExtensionComponent>())
		{
			PawnExtComponent->CheckDefaultInitialization();
		}
	}

	if (bTeamAssigned)
	{
		LogWingmanSpawned();
	}
	else
	{
		// 플레이어 팀이 아직 없으면(INDEX_NONE) 다음 틱에 한 번 더 시도한다.
		World->GetTimerManager().SetTimerForNextTick(FTimerDelegate::CreateUObject(this, &ThisClass::RetryAssignWingmanTeam));
	}
}

bool UAIAgentGameStateComponent::TryAssignWingmanTeam(bool bLogFailure)
{
	AAIController* Controller = WingmanController.Get();
	UWorld* World = GetWorld();
	ULyraTeamSubsystem* TeamSubsystem = World ? World->GetSubsystem<ULyraTeamSubsystem>() : nullptr;
	const UGameInstance* GameInstance = World ? World->GetGameInstance() : nullptr;
	const APlayerController* PlayerController = GameInstance ? GameInstance->GetFirstLocalPlayerController(World) : nullptr;

	const int32 PlayerTeam = (TeamSubsystem && PlayerController) ? TeamSubsystem->FindTeamFromObject(PlayerController) : INDEX_NONE;
	if (!Controller || !TeamSubsystem || PlayerTeam == INDEX_NONE)
	{
		if (bLogFailure)
		{
			UE_LOG(LogAgentWingman, Warning, TEXT("Wingman team assign failed: Controller=%s TeamSubsystem=%d PlayerController=%s PlayerTeam=%d"),
				*GetNameSafe(Controller), TeamSubsystem ? 1 : 0, *GetNameSafe(PlayerController), PlayerTeam);
		}
		return false;
	}

	if (!TeamSubsystem->ChangeTeamForActor(Controller, PlayerTeam))
	{
		if (bLogFailure)
		{
			UE_LOG(LogAgentWingman, Warning, TEXT("Wingman team assign failed: ChangeTeamForActor returned false (%s)"), *GetNameSafe(Controller));
		}
		return false;
	}

	return true;
}

void UAIAgentGameStateComponent::RetryAssignWingmanTeam()
{
	TryAssignWingmanTeam(/*bLogFailure=*/true);
	LogWingmanSpawned();
}

void UAIAgentGameStateComponent::LogWingmanSpawned() const
{
	const AAIController* Controller = WingmanController.Get();
	UWorld* World = GetWorld();
	const ULyraTeamSubsystem* TeamSubsystem = World ? World->GetSubsystem<ULyraTeamSubsystem>() : nullptr;
	const UGameInstance* GameInstance = World ? World->GetGameInstance() : nullptr;
	const APlayerController* PlayerController = GameInstance ? GameInstance->GetFirstLocalPlayerController(World) : nullptr;

	const int32 WingmanTeam = (TeamSubsystem && Controller) ? TeamSubsystem->FindTeamFromObject(Controller) : INDEX_NONE;
	const int32 PlayerTeam = (TeamSubsystem && PlayerController) ? TeamSubsystem->FindTeamFromObject(PlayerController) : INDEX_NONE;

	UE_LOG(LogAgentWingman, Log, TEXT("Wingman spawned: Controller=%s Pawn=%s Team=%d PlayerTeam=%d"),
		*GetNameSafe(Controller), Controller ? *GetNameSafe(Controller->GetPawn()) : TEXT("None"), WingmanTeam, PlayerTeam);
}

// ---------------------------------------------------------------------------
// 요청 상태·월드 컨텍스트·계획 처리(M2.2, 큐는 M3.1)
// 명령 -> 컨텍스트(P1 W1 CP_1~3 E1~3) -> 서브시스템 -> 결과 계획 -> 실행 전 검증 -> 모든 단계를 실행기 큐로.
// ---------------------------------------------------------------------------

UAIAgentSubsystem* UAIAgentGameStateComponent::PrepareCommand(const FString& CommandText, const AController* RequestingController,
	int32& OutRequestId, FPendingCommand& OutPending, FAIAgentProviderRequest& OutRequest)
{
	using namespace AgentWingman::WorldContext;

	OutRequestId = 0;

	// ackMs·moveStartMs·moveEndMs·wallSeconds의 공통 기준(M2.3).
	const double ReceivedSeconds = FPlatformTime::Seconds();

	if (!HasAuthority())
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("Command ignored: no authority"));
		return nullptr;
	}

	UWorld* World = GetWorld();
	UGameInstance* GameInstance = World ? World->GetGameInstance() : nullptr;
	UAIAgentSubsystem* Subsystem = GameInstance ? GameInstance->GetSubsystem<UAIAgentSubsystem>() : nullptr;
	if (!Subsystem)
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("Command ignored: no AIAgentSubsystem"));
		return nullptr;
	}

	OutRequestId = Subsystem->AllocateRequestId();
	// 잡담은 앞 명령을 대신하지 않는다. 기다리던 명령의 대답이 나중에 와도 말하게 둔다.
	UAIAgentSpeechComponent* Speech = OutRequest.bChat ? nullptr : UAIAgentSpeechComponent::FindLocal(World);
	if (Speech)
	{
		Speech->HandleNewCommand(OutRequestId);
	}

	// 즉시 반응: 컨텍스트를 만들고 요청을 보내기 전에 띄운다. ackMs는 메시지를 등록한 시점이고, 그려지는 것은 다음 프레임이다.
	// 잡담에는 "라져!"가 어울리지 않는다. 들은 말과 머리 위의 생각 중 표시가 대신한다.
	double AckMs = -1.0;
	if (!OutRequest.bChat)
	{
		AgentWingman::GameStateComponentPrivate::ShowOnScreen(World, TEXT("라져!"), AgentWingman::GameStateComponentPrivate::AckDisplaySeconds);
		AckMs = (FPlatformTime::Seconds() - ReceivedSeconds) * 1000.0;
	}
	// 새로 한 말 아래에 앞의 대답이 남아 있으면 그 말에 답한 것처럼 보인다.
	else if (UAIAgentVoiceComponent* Voice = UAIAgentVoiceComponent::FindLocal(World))
	{
		Voice->ShowWingmanText(FString(), 0.0, false);
	}

	OutPending.ReceivedSeconds = ReceivedSeconds;
	OutPending.CommandText = CommandText;
	OutPending.bChat = OutRequest.bChat;
	OutPending.ContextEntries = BuildWorldContext(RequestingController);

	OutRequest.CommandText = CommandText;
	OutRequest.WorldContext = BuildContextJson(OutPending.ContextEntries);
	OutRequest.ContextHash = ComputeContextHash(OutPending.ContextEntries);
	OutRequest.ReceivedSeconds = ReceivedSeconds;
	OutRequest.AckMs = AckMs;

	UE_LOG(LogAgentWingman, Log, TEXT("Context %d: %s Hash=%s"), OutRequestId, *DescribeIds(OutPending.ContextEntries), *OutRequest.ContextHash);
	UE_LOG(LogAgentWingman, Log, TEXT("Context %d json: %s"), OutRequestId, *OutRequest.WorldContext);

#if !(UE_BUILD_SHIPPING || UE_BUILD_TEST)
	LastContextEntries = OutPending.ContextEntries;
#endif
	return Subsystem;
}

int32 UAIAgentGameStateComponent::SubmitCommand(const FString& CommandText, AController* RequestingController)
{
	int32 RequestId = 0;
	FPendingCommand Pending;
	FAIAgentProviderRequest Request;
	UAIAgentSubsystem* Subsystem = PrepareCommand(CommandText, RequestingController, RequestId, Pending, Request);
	if (!Subsystem)
	{
		return 0;
	}

	// 규칙 빠른 경로(M2.3): 공급자를 부르지 않는다. 계획은 LLM 결과와 같은 검증·실행을 거친다.
	FAIAgentPlan RulePlan;
	bool bStop = false;
	if (AgentWingman::Rules::IsEnabled() && AgentWingman::Rules::TryMatch(CommandText, RulePlan, &bStop))
	{
		if (bStop)
		{
			// "멈춰"는 응답을 기다리는 앞 명령도 버린다(M3.5). 동료가 죽어 있어 멈춤이 시작되지 못해도, 리스폰 뒤 옛 계획이 실행되지 않는다.
			CancelPendingCommands();
			UpdateThinkingStatus();
		}
		ProcessResult(Subsystem->CompleteRuleRequest(RequestId, Request, RulePlan), Pending);
		return RequestId;
	}

	SendRequest(*Subsystem, RequestId, Request, MoveTemp(Pending));
	return RequestId;
}

bool UAIAgentGameStateComponent::IsChatTooSoon() const
{
	return LastChatSeconds > 0.0 && FPlatformTime::Seconds() - LastChatSeconds < GetDefault<UAIAgentSettings>()->ChatMinIntervalSeconds;
}

void UAIAgentGameStateComponent::TrimChatMemory()
{
	const int32 MaxTurns = FMath::Max(0, GetDefault<UAIAgentSettings>()->ChatMemoryTurns);
	ChatMemory.RemoveAt(0, FMath::Max(0, ChatMemory.Num() - MaxTurns));
}

int32 UAIAgentGameStateComponent::SubmitChat(const FString& Text, AController* RequestingController)
{
	const bool bEnabled = GetDefault<UAIAgentSettings>()->bChatEnabled;
	if (!bEnabled || IsChatTooSoon())
	{
		UE_LOG(LogAgentWingman, Log, TEXT("Chat ignored: Reason=%s Text=\"%s\""), bEnabled ? TEXT("TooSoon") : TEXT("Disabled"), *Text);
		return 0;
	}

	int32 RequestId = 0;
	FPendingCommand Pending;
	FAIAgentProviderRequest Request;
	Request.bChat = true;
	// 실행 중에 설정을 줄였을 수 있다.
	TrimChatMemory();
	Request.ChatHistory = ChatMemory;
	UE_LOG(LogAgentWingman, Log, TEXT("Chat received: Text=\"%s\" Memory=%d"), *Text, ChatMemory.Num());
	UAIAgentSubsystem* Subsystem = PrepareCommand(Text, RequestingController, RequestId, Pending, Request);
	if (!Subsystem)
	{
		return 0;
	}
	LastChatSeconds = FPlatformTime::Seconds();
	SendRequest(*Subsystem, RequestId, Request, MoveTemp(Pending));
	return RequestId;
}

void UAIAgentGameStateComponent::SendRequest(UAIAgentSubsystem& Subsystem, int32 RequestId, const FAIAgentProviderRequest& Request, FPendingCommand&& Pending)
{
	// 공급자가 이 호출 안에서 완료를 부를 수 있어 먼저 넣는다. 즉시 실패(false)면 완료가 오지 않으므로 바로 뺀다.
	PendingCommands.Add(RequestId, MoveTemp(Pending));

	FAIAgentProviderResult Failure;
	const bool bStarted = Subsystem.StartRequest(RequestId, Request,
		FAIAgentProviderCompleteDelegate::CreateUObject(this, &ThisClass::HandleRequestComplete), Failure);
	if (!bStarted)
	{
		FPendingCommand Failed;
		PendingCommands.RemoveAndCopyValue(RequestId, Failed);
		UpdateThinkingStatus();
		ProcessResult(Failure, Failed);
	}
	else if (FPendingCommand* Started = PendingCommands.Find(RequestId))
	{
		// 어느 공급자가 받았는지는 시작한 뒤에 안다(진행 중 요청이 있으면 앞 공급자를 그대로 쓴다). 이 호출 안에서 끝났으면 이미 목록에 없다.
		Started->Provider = Subsystem.GetInFlightProvider(RequestId);
		UpdateThinkingStatus();
	}
}

int32 UAIAgentGameStateComponent::GetControlPointCount() const
{
	UWorld* World = GetWorld();
	const UAIAgentSettings* Settings = GetDefault<UAIAgentSettings>();
	UClass* ControlPointClass = World && !Settings->ControlPointClass.IsNull() ? Settings->ControlPointClass.LoadSynchronous() : nullptr;
	int32 Count = 0;
	if (ControlPointClass)
	{
		for (TActorIterator<AActor> It(World, ControlPointClass); It; ++It)
		{
			++Count;
		}
	}
	return Count;
}

TArray<AgentWingman::WorldContext::FEntry> UAIAgentGameStateComponent::BuildWorldContext(const AController* RequestingController)
{
	using namespace AgentWingman::WorldContext;

	TArray<FEntry> Entries;
	UWorld* World = GetWorld();
	if (!World)
	{
		return Entries;
	}

	const AAIController* Wingman = WingmanController.Get();
	const APawn* WingmanPawn = Wingman ? Wingman->GetPawn() : nullptr;

	auto AddEntry = [&Entries, WingmanPawn](const FString& Id, const TCHAR* Kind, AActor* Actor)
	{
		FEntry Entry;
		Entry.Id = Id;
		Entry.Kind = Kind;
		Entry.Actor = Actor;
		if (WingmanPawn && Actor)
		{
			Entry.DistanceMeters = FVector::Dist(WingmanPawn->GetActorLocation(), Actor->GetActorLocation()) / 100.f;
		}
		Entries.Add(MoveTemp(Entry));
	};

	APawn* PlayerPawn = RequestingController ? RequestingController->GetPawn() : nullptr;
	if (PlayerPawn)
	{
		AddEntry(TEXT("P1"), KindPlayer, PlayerPawn);
	}
	if (WingmanPawn)
	{
		AddEntry(TEXT("W1"), KindWingman, const_cast<APawn*>(WingmanPawn));
	}

	// 거점: 설정 클래스(B_ControlPointVolume)의 액터를 이름순으로 CP_1~ (A/B/C 글자 매핑은 M5).
	const UAIAgentSettings* Settings = GetDefault<UAIAgentSettings>();
	UClass* ControlPointClass = Settings->ControlPointClass.IsNull() ? nullptr : Settings->ControlPointClass.LoadSynchronous();
	if (ControlPointClass)
	{
		TArray<AActor*> ControlPoints;
		TArray<FString> Names;
		for (TActorIterator<AActor> It(World, ControlPointClass); It; ++It)
		{
			ControlPoints.Add(*It);
			Names.Add(It->GetName());
		}

		const TArray<int32> Order = MakeNameOrder(Names);
		TArray<FString> Mapping;
		for (int32 Number = 0; Number < Order.Num(); ++Number)
		{
			const FString Id = FString::Printf(TEXT("CP_%d"), Number + 1);
			AddEntry(Id, KindControlPoint, ControlPoints[Order[Number]]);
			Mapping.Add(FString::Printf(TEXT("%s=%s"), *Id, *Names[Order[Number]]));
		}

		if (!bLoggedControlPointMapping)
		{
			bLoggedControlPointMapping = true;
			UE_LOG(LogAgentWingman, Log, TEXT("Context control points: %s"), Mapping.Num() > 0 ? *FString::Join(Mapping, TEXT(" ")) : TEXT("(none)"));
		}
	}
	else if (!bLoggedControlPointMapping)
	{
		bLoggedControlPointMapping = true;
		UE_LOG(LogAgentWingman, Warning, TEXT("Context control points skipped: cannot load ControlPointClass %s"), *Settings->ControlPointClass.ToString());
	}

	// 적(M3.2): 번호는 명령마다 가까운 순으로 새로 매긴다. 벽 너머 적도 넣는다(M3 결정).
	// 동료 폰이 없으면 순서만 플레이어 기준으로 정한다.
	if (const APawn* Origin = WingmanPawn ? WingmanPawn : PlayerPawn)
	{
		const TArray<AActor*> Enemies = FindNearestEnemies(*Origin);
		for (int32 Index = 0; Index < Enemies.Num(); ++Index)
		{
			AddEntry(FString::Printf(TEXT("E%d"), Index + 1), KindEnemy, Enemies[Index]);
		}
	}

	return Entries;
}

TArray<AActor*> UAIAgentGameStateComponent::FindNearestEnemies(const AActor& Origin) const
{
	TArray<AActor*> Nearest;
	UWorld* World = GetWorld();
	const AAIController* Wingman = WingmanController.Get();
	const ULyraTeamSubsystem* TeamSubsystem = World ? World->GetSubsystem<ULyraTeamSubsystem>() : nullptr;
	if (!Wingman || !TeamSubsystem)
	{
		return Nearest;
	}

	TArray<AActor*> Enemies;
	TArray<double> Distances;
	for (TActorIterator<APawn> It(World); It; ++It)
	{
		const ULyraHealthComponent* Health = ULyraHealthComponent::FindHealthComponent(*It);
		if (Health && !Health->IsDeadOrDying() && TeamSubsystem->CompareTeams(Wingman, *It) == ELyraTeamComparison::DifferentTeams)
		{
			Enemies.Add(*It);
			Distances.Add(FVector::Dist(Origin.GetActorLocation(), It->GetActorLocation()));
		}
	}

	for (const int32 Index : AgentWingman::WorldContext::MakeNearestOrder(Distances, AgentWingman::WorldContext::MaxEnemyEntries))
	{
		Nearest.Add(Enemies[Index]);
	}
	return Nearest;
}

void UAIAgentGameStateComponent::HandleRequestComplete(const FAIAgentProviderResult& Result)
{
	FPendingCommand Pending;
	if (!PendingCommands.RemoveAndCopyValue(Result.RequestId, Pending))
	{
		UE_LOG(LogAgentWingman, Log, TEXT("Request %d discarded: not pending"), Result.RequestId);
		return;
	}
	UpdateThinkingStatus();

	ProcessResult(Result, Pending);
}

void UAIAgentGameStateComponent::ProcessResult(const FAIAgentProviderResult& Result, const FPendingCommand& Command)
{
	using namespace AgentWingman::GameStateComponentPrivate;

	const FAIAgentCommandSource Source = AgentWingman::Status::MakeSource(Result);

	if (Command.bChat)
	{
		ProcessChatResult(Result, Command);
		return;
	}

	// 실패·텍스트 답은 서브시스템이 이미 로그로 남겼다(Request %d failed / done Result=TextOnly). 여기서는 화면에만 띄운다.
	if (!Result.IsSuccess())
	{
		ReportProblem(Command.CommandText, Source, LexToString(Result.Failure));
		Speak(GetWorld(), Result.RequestId, AgentWingman::Speech::MakeSpokenProblem(LexToString(Result.Failure)), Command.ReceivedSeconds);
		return;
	}
	if (!Result.ParseResult.IsPlan())
	{
		ShowReply(GetWorld(), Result.ParseResult.Text);
		Speak(GetWorld(), Result.RequestId, AgentWingman::Speech::MakeSpokenText(Result.ParseResult.Text, false), Command.ReceivedSeconds);
		return;
	}

	ExecutePlan(Result.RequestId, Result.ParseResult.Plan, Command, Source);
}

void UAIAgentGameStateComponent::ProcessChatResult(const FAIAgentProviderResult& Result, const FPendingCommand& Command)
{
	using namespace AgentWingman::GameStateComponentPrivate;

	if (!Result.IsSuccess())
	{
		// 하던 행동과는 상관없으므로 머리 위 상태에는 실패를 띄우지 않는다.
		const FString Sorry = TEXT("지금은 대답하기 어려워.");
		ShowOnScreen(GetWorld(), Sorry, ReplyDisplaySeconds, LexToString(Result.Failure));
		Speak(GetWorld(), Result.RequestId, Sorry, Command.ReceivedSeconds);
		return;
	}

	FString Reply = Result.ParseResult.Text;
	if (Result.ParseResult.IsPlan())
	{
		// 도구를 주지 않았는데도 계획이 왔다. 말만 쓰고 단계는 버린다.
		UE_LOG(LogAgentWingman, Warning, TEXT("Chat plan ignored: Steps=%d (Request %d)"), Result.ParseResult.Plan.Steps.Num(), Result.RequestId);
		Reply = Result.ParseResult.Plan.Reply;
	}
	TArray<FString> Words;
	Reply.ParseIntoArrayWS(Words);
	Reply = FString::Join(Words, TEXT(" "));
	const int32 MaxChars = GetDefault<UAIAgentSettings>()->ChatMaxReplyChars;
	if (MaxChars > 0)
	{
		Reply = AgentWingman::Speech::Shorten(Reply, MaxChars);
	}
	if (!Reply.IsEmpty())
	{
		ChatMemory.Add({ Command.CommandText, Reply });
		TrimChatMemory();
	}
	ShowReply(GetWorld(), Reply);
	Speak(GetWorld(), Result.RequestId, AgentWingman::Speech::MakeSpokenText(Reply, false), Command.ReceivedSeconds);
}

void UAIAgentGameStateComponent::ExecutePlan(int32 RequestId, const FAIAgentPlan& SourcePlan, const FPendingCommand& Command, const FAIAgentCommandSource& Source)
{
	using namespace AgentWingman::WorldContext;
	using namespace AgentWingman::GameStateComponentPrivate;

	// 화면: 실행하면 Reply, 거부·추월·실행 불가면 이유만 띄운다("가는 중"과 거부 이유가 함께 보이지 않게).
	const TArray<FEntry>& ContextEntries = Command.ContextEntries;

	// 모델이 멋대로 붙인 지키기 시간을 뺀다(M3.8). 규칙·콘솔 계획은 쓴 그대로 실행한다.
	FAIAgentPlan Plan = SourcePlan;
	if (Source.Kind == EAIAgentSourceKind::LLM || Source.Kind == EAIAgentSourceKind::Recording)
	{
		const float DroppedSeconds = DropUnspokenHoldDuration(Command.CommandText, Plan);
		if (DroppedSeconds > 0.f)
		{
			UE_LOG(LogAgentWingman, Log, TEXT("Plan adjusted: dropped unspoken hold duration %.1fs from steps[%d] (Request %d)"), DroppedSeconds, Plan.Steps.Num() - 1, RequestId);
		}
	}

	// 단계가 없는 계획은 답만 띄운다. 진행 중인 큐는 그대로다.
	if (Plan.Steps.IsEmpty())
	{
		UE_LOG(LogAgentWingman, Log, TEXT("Plan has no steps: reply only (Request %d)"), RequestId);
		ShowReply(GetWorld(), Plan.Reply);
		Speak(GetWorld(), RequestId, AgentWingman::Speech::MakeSpokenText(Plan.Reply, false), Command.ReceivedSeconds);
		return;
	}

	// 1) 실행 전 검증: 모든 단계의 행동과 TargetId. 하나라도 걸리면 전체를 거절하고 진행 중인 큐는 건드리지 않는다.
	FString Reason;
	if (!ValidatePlanForExecution(ContextEntries, Plan, Reason))
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("Plan rejected: Reason=%s (Request %d)"), *Reason, RequestId);
		ReportProblem(Command.CommandText, Source, Reason);
		Speak(GetWorld(), RequestId, AgentWingman::Speech::MakeSpokenProblem(Reason), Command.ReceivedSeconds);
		return;
	}

	// 2) 더 새로운 명령의 계획이 이미 시작됐으면 늦게 온 옛 계획으로 덮어쓰지 않는다(M2.3).
	if (AgentWingman::Rules::IsSuperseded(RequestId, LastPlanRequestId))
	{
		UE_LOG(LogAgentWingman, Log, TEXT("Plan not executed: Reason=Superseded By=%d (Request %d)"), LastPlanRequestId, RequestId);
		// 화면에는 띄우지 않는다. 지금 하는 더 새로운 명령의 대답을 가리게 된다.
		return;
	}

	// 3) 실행기
	AAIController* Wingman = WingmanController.Get();
	UAIAgentActionComponent* Executor = Wingman ? Wingman->FindComponentByClass<UAIAgentActionComponent>() : nullptr;
	if (!Executor)
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("Plan not executed: Reason=NoWingman Controller=%s (Request %d)"), *GetNameSafe(Wingman), RequestId);
		ReportProblem(Command.CommandText, Source, TEXT("NoWingman"));
		return;
	}

	// 대상은 명령 시점 컨텍스트로 푼다. 단계를 시작할 때 실행기가 다시 확인한다.
	TArray<AgentWingman::Queue::FStep> QueueSteps = AgentWingman::Queue::BuildSteps(ContextEntries, Plan);

	Executor->OnQueueFinished.BindUObject(this, &ThisClass::HandleQueueFinished);
	Executor->OnStepActivity.BindUObject(this, &ThisClass::HandleStepActivity);
	const FString PreviousCommandText = ExecutingCommandText;
	const FAIAgentCommandSource PreviousSource = ExecutingSource;
	ExecutingCommandText = Command.CommandText;
	ExecutingSource = Source;
	if (!Executor->StartPlan(RequestId, MoveTemp(QueueSteps), Command.ReceivedSeconds, Reason))
	{
		// 시작하지 못했으므로 진행 중인 큐와 LastPlanRequestId는 그대로 둔다.
		UE_LOG(LogAgentWingman, Warning, TEXT("Plan not executed: Reason=%s (Request %d)"), *Reason, RequestId);
		ExecutingCommandText = PreviousCommandText;
		ExecutingSource = PreviousSource;
		ReportProblem(Command.CommandText, Source, Reason);
		Speak(GetWorld(), RequestId, AgentWingman::Speech::MakeSpokenProblem(Reason), Command.ReceivedSeconds);
		return;
	}

	LastPlanRequestId = RequestId;
	// 시작하자마자 실패했으면(경로 없음 등) 이유는 HandleQueueFinished가 이미 띄웠다.
	const bool bFailed = LastFailedPlanRequestId == RequestId;
	if (!bFailed)
	{
		ShowReply(GetWorld(), Plan.Reply);
	}
	Speak(GetWorld(), RequestId, bFailed ? AgentWingman::Speech::MakeSpokenProblem(LastFailedPlanReason) : AgentWingman::Speech::MakeSpokenText(Plan.Reply, true), Command.ReceivedSeconds);
}

void UAIAgentGameStateComponent::HandleQueueFinished(int32 RequestId, AgentWingman::Queue::EQueueResult Result, const FString& Reason)
{
	using AgentWingman::Queue::EQueueResult;

	UAIAgentStatusComponent* Status = GetWingmanStatus();
	if (Status && (Result == EQueueResult::Success || Result == EQueueResult::Failed))
	{
		Status->FinishWork(Result == EQueueResult::Success, Reason == AgentWingman::Queue::HoldingResult);
	}

	if (Result == EQueueResult::Failed)
	{
		LastFailedPlanRequestId = RequestId;
		LastFailedPlanReason = Reason;
		ReportProblem(ExecutingCommandText, ExecutingSource, Reason);
	}
	else if (Result == EQueueResult::WingmanDied)
	{
		// 머리 위의 "쓰러짐"은 상태 컴포넌트가 사망을 직접 보고 띄운다.
		LastFailedPlanRequestId = RequestId;
		LastFailedPlanReason = Reason;
		AgentWingman::GameStateComponentPrivate::ShowProblem(GetWorld(), Reason);
	}
}

void UAIAgentGameStateComponent::HandleStepActivity(int32 RequestId, const AgentWingman::Queue::FStep& Step, int32 StepNumber, int32 StepCount, AgentWingman::Queue::EStepPhase Phase)
{
	if (UAIAgentStatusComponent* Status = GetWingmanStatus())
	{
		using AgentWingman::Queue::EStepPhase;

		EAIAgentWingmanActivity Activity = EAIAgentWingmanActivity::Holding;
		if (AgentWingman::Queue::IsFollowStep(Step))
		{
			Activity = Phase == EStepPhase::FollowStanding ? EAIAgentWingmanActivity::FollowStanding : EAIAgentWingmanActivity::FollowMoving;
		}
		else if (Phase == EStepPhase::Started && AgentWingman::Queue::StepNeedsMove(Step))
		{
			Activity = EAIAgentWingmanActivity::Moving;
		}
		else if (Phase == EStepPhase::Started && Step.Action == AgentWingman::WorldContext::CastAbilityAction)
		{
			Activity = EAIAgentWingmanActivity::Aiming;
		}
		else if (Phase == EStepPhase::Approaching)
		{
			Activity = EAIAgentWingmanActivity::Approaching;
		}
		Status->SetActivity(ExecutingCommandText, ExecutingSource, Activity, Step.TargetId, StepNumber, StepCount,
			/*bKeepProblem=*/Phase == EStepPhase::FollowMoving || Phase == EStepPhase::FollowStanding);
	}
}

UAIAgentStatusComponent* UAIAgentGameStateComponent::GetWingmanStatus() const
{
	const AAIController* Wingman = WingmanController.Get();
	return Wingman && Wingman->PlayerState ? Wingman->PlayerState->FindComponentByClass<UAIAgentStatusComponent>() : nullptr;
}

void UAIAgentGameStateComponent::UpdateThinkingStatus()
{
	int32 NewestId = 0;
	for (const TPair<int32, FPendingCommand>& Pair : PendingCommands)
	{
		NewestId = FMath::Max(NewestId, Pair.Key);
	}
	if (UAIAgentStatusComponent* Status = GetWingmanStatus())
	{
		const FPendingCommand* Newest = PendingCommands.Find(NewestId);
		Status->SetThinking(Newest ? Newest->CommandText : FString(), AgentWingman::Status::MakeSource(Newest ? Newest->Provider : FString()));
	}
}

void UAIAgentGameStateComponent::ReportProblem(const FString& CommandText, const FAIAgentCommandSource& Source, const FString& Reason)
{
	AgentWingman::GameStateComponentPrivate::ShowProblem(GetWorld(), Reason);
	if (UAIAgentStatusComponent* Status = GetWingmanStatus())
	{
		Status->ReportProblem(CommandText, Source, Reason);
	}
}

#if !(UE_BUILD_SHIPPING || UE_BUILD_TEST)
void UAIAgentGameStateComponent::ToggleDebugTargets()
{
	if (!HasAuthority())
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("Debug.ShowTargets: skipped (no authority)"));
		return;
	}

	bShowDebugTargets = !bShowDebugTargets;
	UE_LOG(LogAgentWingman, Log, TEXT("Debug.ShowTargets: %s"), bShowDebugTargets ? TEXT("on") : TEXT("off"));
	DrawDebugTargets();
}

void UAIAgentGameStateComponent::DrawDebugTargets()
{
	using namespace AgentWingman::WorldContext;

	UWorld* World = GetWorld();
	if (!bShowDebugTargets || !World)
	{
		return;
	}

	// 명령이 쓰는 것과 같은 함수로 번호를 매긴다(화면의 CP_n = 명령의 CP_n).
	// 적 번호는 지금 가까운 순이라, 적이 둘 이상이면 마지막 명령의 E번호(Debug.KillTarget 기준)와 다를 수 있다.
	for (const FEntry& Entry : BuildWorldContext(World->GetFirstPlayerController()))
	{
		const AActor* Actor = Entry.Actor.Get();
		if (!Actor || Entry.Kind == KindPlayer)
		{
			continue;
		}

		const bool bWingman = Entry.Kind == KindWingman;
		const FVector Base = Actor->GetActorLocation();
		const bool bEnemy = Entry.Kind == KindEnemy;
		const FVector LabelLocation = Base + FVector(0.0, 0.0, bWingman || bEnemy ? 130.0 : 300.0);
		const FColor Color = bWingman ? FColor::Cyan : (bEnemy ? FColor::Red : FColor::Yellow);
		// 거리는 동료 기준(m).
		const FString Label = (bWingman || Entry.DistanceMeters < 0.f) ? Entry.Id : FString::Printf(TEXT("%s (%.0fm)"), *Entry.Id, Entry.DistanceMeters);

		// 글자는 Duration 0, 선은 수명 없음: 둘 다 한 프레임만 그려진다. 벽 너머로도 보인다.
		DrawDebugString(World, LabelLocation, Label, nullptr, Color, 0.f, /*bDrawShadow=*/true, /*FontScale=*/2.f);
		if (!bWingman)
		{
			DrawDebugLine(World, Base, LabelLocation, Color, false, -1.f, SDPG_Foreground, 4.f);
		}
	}

	World->GetTimerManager().SetTimerForNextTick(FTimerDelegate::CreateUObject(this, &ThisClass::DrawDebugTargets));
}

void UAIAgentGameStateComponent::SubmitDebugPlan(const FString& PlanJson, AController* RequestingController)
{
	int32 RequestId = 0;
	FPendingCommand Pending;
	FAIAgentProviderRequest Request;
	UAIAgentSubsystem* Subsystem = PrepareCommand(PlanJson, RequestingController, RequestId, Pending, Request);
	if (!Subsystem)
	{
		return;
	}

	// 머리 위에 JSON 원문을 띄우지 않는다.
	Pending.CommandText = TEXT("시험 계획");
	const FAIAgentParseResult ParseResult = AgentWingman::PlanParser::ParseSubmitPlanArguments(PlanJson);
	ProcessResult(Subsystem->CompleteLocalRequest(RequestId, Request, ParseResult, AgentWingman::Metrics::DebugProviderName), Pending);
}

void UAIAgentGameStateComponent::KillDebugTarget(const FString& TargetId)
{
	const AgentWingman::WorldContext::FEntry* Entry = AgentWingman::WorldContext::FindEntry(LastContextEntries, TargetId);
	ALyraCharacter* Character = Entry ? Cast<ALyraCharacter>(Entry->Actor.Get()) : nullptr;
	ULyraHealthComponent* Health = ULyraHealthComponent::FindHealthComponent(Character);
	if (!HasAuthority() || !Health)
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("Debug.KillTarget: skipped (Id=%s InLastContext=%d LyraCharacter=%s Health=%d Authority=%d)"),
			*TargetId, Entry ? 1 : 0, *GetNameSafe(Character), Health ? 1 : 0, HasAuthority() ? 1 : 0);
		return;
	}
	UE_LOG(LogAgentWingman, Log, TEXT("Debug.KillTarget: Id=%s Pawn=%s"), *TargetId, *GetNameSafe(Character));
	Health->DamageSelfDestruct();
}

void UAIAgentGameStateComponent::ThrowDebugGrenade(const FString& TargetId)
{
	const AgentWingman::WorldContext::FEntry* Entry = AgentWingman::WorldContext::FindEntry(LastContextEntries, TargetId);
	const AAIController* Wingman = WingmanController.Get();
	UAIAgentActionComponent* Executor = Wingman ? Wingman->FindComponentByClass<UAIAgentActionComponent>() : nullptr;

	AgentWingman::Grenade::FThrow Throw;
	FString Reason;
	if (!HasAuthority() || !Executor)
	{
		Reason = TEXT("NoWingman");
	}
	else if (!Entry)
	{
		Reason = TEXT("UnknownTarget:") + TargetId;
	}
	else if (Entry->Kind == AgentWingman::WorldContext::KindWingman)
	{
		Reason = TEXT("TargetIsSelf:") + TargetId;
	}
	else if (Executor->CheckGrenadeReady(Reason) && Executor->PlanGrenade(Entry->Actor.Get(), Throw, Reason) && Executor->ThrowGrenade(Throw, Reason))
	{
		UE_LOG(LogAgentWingman, Log, TEXT("Debug.ThrowGrenade: thrown Id=%s"), *TargetId);
		return;
	}

	UE_LOG(LogAgentWingman, Log, TEXT("Debug.ThrowGrenade: not thrown Id=%s Reason=%s"), *TargetId, *Reason);
	AgentWingman::GameStateComponentPrivate::ShowProblem(GetWorld(), Reason);
}

// 인자가 '{'로 시작하면 콘솔 토큰 분리가 안쪽 따옴표를 그대로 남긴다(Parse.cpp:970~1010). 따옴표 밖 공백에서 나뉜 조각은 다시 잇는다.
static FAutoConsoleCommandWithWorldAndArgs GAgentWingmanDebugPlanCommand(
	TEXT("AgentWingman.Debug.Plan"),
	TEXT("시험용: LLM 없이 계획을 넣는다(Development 전용). 예: AgentWingman.Debug.Plan {\"reply\":\"ok\",\"steps\":[{\"action\":\"MoveToTarget\",\"targetId\":\"CP_1\"}]}"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		const AGameStateBase* GameState = World ? World->GetGameState() : nullptr;
		UAIAgentGameStateComponent* Component = GameState ? GameState->FindComponentByClass<UAIAgentGameStateComponent>() : nullptr;
		if (!Component)
		{
			UE_LOG(LogAgentWingman, Warning, TEXT("Debug.Plan: skipped (no AIAgentGameStateComponent)"));
			return;
		}
		Component->SubmitDebugPlan(FString::Join(Args, TEXT(" ")), World->GetFirstPlayerController());
	}));

static FAutoConsoleCommandWithWorldAndArgs GAgentWingmanKillTargetCommand(
	TEXT("AgentWingman.Debug.KillTarget"),
	TEXT("시험용: 가장 최근 명령의 컨텍스트 ID로 Lyra 캐릭터를 자멸시킨다(권한 쪽, Development 전용). 예: AgentWingman.Debug.KillTarget P1"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		const AGameStateBase* GameState = World ? World->GetGameState() : nullptr;
		UAIAgentGameStateComponent* Component = GameState ? GameState->FindComponentByClass<UAIAgentGameStateComponent>() : nullptr;
		if (!Component || Args.Num() != 1)
		{
			UE_LOG(LogAgentWingman, Warning, TEXT("Debug.KillTarget: skipped (Component=%d Args=%d, one ID expected)"), Component ? 1 : 0, Args.Num());
			return;
		}
		Component->KillDebugTarget(Args[0]);
	}));

static FAutoConsoleCommandWithWorldAndArgs GAgentWingmanThrowGrenadeCommand(
	TEXT("AgentWingman.Debug.ThrowGrenade"),
	TEXT("시험용: 가장 최근 명령의 컨텍스트 ID로 동료가 수류탄을 바로 던진다(권한 쪽, Development 전용). 예: AgentWingman.Debug.ThrowGrenade E1"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		const AGameStateBase* GameState = World ? World->GetGameState() : nullptr;
		UAIAgentGameStateComponent* Component = GameState ? GameState->FindComponentByClass<UAIAgentGameStateComponent>() : nullptr;
		if (!Component || Args.Num() != 1)
		{
			UE_LOG(LogAgentWingman, Warning, TEXT("Debug.ThrowGrenade: skipped (Component=%d Args=%d, one ID expected)"), Component ? 1 : 0, Args.Num());
			return;
		}
		Component->ThrowDebugGrenade(Args[0]);
	}));

static FAutoConsoleCommandWithWorld GAgentWingmanShowTargetsCommand(
	TEXT("AgentWingman.Debug.ShowTargets"),
	TEXT("시험용: 거점(CP_n)·동료(W1)·적(En)의 ID를 화면에 표시한다. 다시 넣으면 끈다(권한 쪽, Development 전용)."),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
	{
		const AGameStateBase* GameState = World ? World->GetGameState() : nullptr;
		UAIAgentGameStateComponent* Component = GameState ? GameState->FindComponentByClass<UAIAgentGameStateComponent>() : nullptr;
		if (!Component)
		{
			UE_LOG(LogAgentWingman, Warning, TEXT("Debug.ShowTargets: skipped (no AIAgentGameStateComponent)"));
			return;
		}
		Component->ToggleDebugTargets();
	}));

// 시험용: 동료 폰을 자멸시킨다. ULyraHealthComponent::DamageSelfDestruct는 UE_API(LyraHealthComponent.h:87).
static FAutoConsoleCommandWithWorld GAgentWingmanKillWingmanCommand(
	TEXT("AgentWingman.Debug.KillWingman"),
	TEXT("시험용: AgentWingman 동료 폰을 자멸시킨다(권한 쪽, Development 전용)."),
	FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
	{
		const AGameStateBase* GameState = World ? World->GetGameState() : nullptr;
		const UAIAgentGameStateComponent* Component = GameState ? GameState->FindComponentByClass<UAIAgentGameStateComponent>() : nullptr;
		const AAIController* Wingman = Component ? Component->GetWingmanController() : nullptr;
		APawn* Pawn = Wingman ? Wingman->GetPawn() : nullptr;
		ULyraHealthComponent* Health = ULyraHealthComponent::FindHealthComponent(Pawn);
		if (!Health || !Pawn->HasAuthority())
		{
			UE_LOG(LogAgentWingman, Warning, TEXT("Debug.KillWingman: skipped (Component=%d Wingman=%s Pawn=%s Health=%d)"),
				Component ? 1 : 0, *GetNameSafe(Wingman), *GetNameSafe(Pawn), Health ? 1 : 0);
			return;
		}
		UE_LOG(LogAgentWingman, Log, TEXT("Debug.KillWingman: Pawn=%s"), *GetNameSafe(Pawn));
		Health->DamageSelfDestruct();
	}));
#endif
