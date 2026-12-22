#include "AIAgentGameStateComponent.h"

#include "AIAgentActionComponent.h"
#include "AIAgentProviderTypes.h"
#include "AIAgentRules.h"
#include "AIAgentSettings.h"
#include "AIAgentSubsystem.h"
#include "AIController.h"
#include "AgentWingmanLog.h"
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

	// 화면 텍스트(M2.3). 위젯·몸짓은 M8.
	constexpr float AckDisplaySeconds = 3.f;
	constexpr float ReplyDisplaySeconds = 6.f;
	constexpr int32 MaxDisplayLength = 200;

	/**
	 * 동료의 말을 화면에 띄운다. Shipping·Test에서는 아무것도 나오지 않는다(UnrealEngine.cpp:12468).
	 * GEngine 메시지는 모든 뷰포트에 나온다. 명령한 플레이어에게만 보내는 것은 M6(RPC).
	 */
	void ShowOnScreen(const FString& Text, float Seconds, const FColor& Color)
	{
		if (!GEngine)
		{
			return;
		}
		FString Line = Text.Left(MaxDisplayLength);
		Line.ReplaceInline(TEXT("\r"), TEXT(" "));
		Line.ReplaceInline(TEXT("\n"), TEXT(" "));
		GEngine->AddOnScreenDebugMessage(INDEX_NONE, Seconds, Color, FString::Printf(TEXT("%s: %s"), WingmanName, *Line),
			/*bNewerOnTop=*/true, FVector2D(1.5, 1.5));
	}

	void ShowReply(const FString& Reply)
	{
		if (!Reply.TrimStartAndEnd().IsEmpty())
		{
			ShowOnScreen(Reply, ReplyDisplaySeconds, FColor::Cyan);
		}
	}

	void ShowProblem(const FString& Reason)
	{
		ShowOnScreen(FString::Printf(TEXT("그건 안 되겠어 (%s)"), *Reason), ReplyDisplaySeconds, FColor::Orange);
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
	// 자기 요청을 취소한다. 서브시스템은 목록에서 지워 늦은 응답을 버린다(HTTP는 Deinitialize의 CancelAll이 끊는다).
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

	UnbindNavGenerationFinished();

	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearAllTimersForObject(this);
	}

	Super::EndPlay(EndPlayReason);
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
// 요청 상태·월드 컨텍스트·계획 처리(M2.2)
// 명령 -> 컨텍스트(P1 W1 CP_1~3) -> 서브시스템 -> 결과 계획 -> 대상 검증 -> 첫 MoveToTarget만 실행기로.
// ---------------------------------------------------------------------------

int32 UAIAgentGameStateComponent::SubmitCommand(const FString& CommandText, AController* RequestingController)
{
	using namespace AgentWingman::WorldContext;

	// ackMs·moveStartMs·moveEndMs·wallSeconds의 공통 기준(M2.3).
	const double ReceivedSeconds = FPlatformTime::Seconds();

	if (!HasAuthority())
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("Command ignored: no authority"));
		return 0;
	}

	UWorld* World = GetWorld();
	UGameInstance* GameInstance = World ? World->GetGameInstance() : nullptr;
	UAIAgentSubsystem* Subsystem = GameInstance ? GameInstance->GetSubsystem<UAIAgentSubsystem>() : nullptr;
	if (!Subsystem)
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("Command ignored: no AIAgentSubsystem"));
		return 0;
	}

	const int32 RequestId = Subsystem->AllocateRequestId();

	// 즉시 반응: 컨텍스트를 만들고 요청을 보내기 전에 띄운다. ackMs는 메시지를 등록한 시점이고, 그려지는 것은 다음 프레임이다.
	AgentWingman::GameStateComponentPrivate::ShowOnScreen(TEXT("라져!"), AgentWingman::GameStateComponentPrivate::AckDisplaySeconds, FColor::White);
	const double AckMs = (FPlatformTime::Seconds() - ReceivedSeconds) * 1000.0;

	FPendingCommand Pending;
	Pending.ReceivedSeconds = ReceivedSeconds;
	Pending.CommandText = CommandText;
	Pending.ContextEntries = BuildWorldContext(RequestingController);

	FAIAgentProviderRequest Request;
	Request.CommandText = CommandText;
	Request.WorldContext = BuildContextJson(Pending.ContextEntries);
	Request.ContextHash = ComputeContextHash(Pending.ContextEntries);
	Request.ReceivedSeconds = ReceivedSeconds;
	Request.AckMs = AckMs;

	UE_LOG(LogAgentWingman, Log, TEXT("Context %d: %s Hash=%s"), RequestId, *DescribeIds(Pending.ContextEntries), *Request.ContextHash);
	UE_LOG(LogAgentWingman, Log, TEXT("Context %d json: %s"), RequestId, *Request.WorldContext);

	// 규칙 빠른 경로(M2.3): 공급자를 부르지 않는다. 계획은 LLM 결과와 같은 검증·실행을 거친다.
	FAIAgentPlan RulePlan;
	if (AgentWingman::Rules::IsEnabled() && AgentWingman::Rules::TryMatch(CommandText, RulePlan))
	{
		ProcessResult(Subsystem->CompleteRuleRequest(RequestId, Request, RulePlan), Pending);
		return RequestId;
	}

	// 공급자가 이 호출 안에서 완료를 부를 수 있어 먼저 넣는다. 즉시 실패(false)면 완료가 오지 않으므로 바로 뺀다.
	PendingCommands.Add(RequestId, MoveTemp(Pending));

	FAIAgentProviderResult Failure;
	const bool bStarted = Subsystem->StartRequest(RequestId, Request,
		FAIAgentProviderCompleteDelegate::CreateUObject(this, &ThisClass::HandleRequestComplete), Failure);
	if (!bStarted)
	{
		FPendingCommand Failed;
		PendingCommands.RemoveAndCopyValue(RequestId, Failed);
		ProcessResult(Failure, Failed);
	}
	return RequestId;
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

	if (APawn* PlayerPawn = RequestingController ? RequestingController->GetPawn() : nullptr)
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

	return Entries;
}

void UAIAgentGameStateComponent::HandleRequestComplete(const FAIAgentProviderResult& Result)
{
	FPendingCommand Pending;
	if (!PendingCommands.RemoveAndCopyValue(Result.RequestId, Pending))
	{
		UE_LOG(LogAgentWingman, Log, TEXT("Request %d discarded: not pending"), Result.RequestId);
		return;
	}

	ProcessResult(Result, Pending);
}

void UAIAgentGameStateComponent::ProcessResult(const FAIAgentProviderResult& Result, const FPendingCommand& Command)
{
	using namespace AgentWingman::GameStateComponentPrivate;

	// 실패·텍스트 답은 서브시스템이 이미 로그로 남겼다(Request %d failed / done Result=TextOnly). 여기서는 화면에만 띄운다.
	if (!Result.IsSuccess())
	{
		ShowProblem(LexToString(Result.Failure));
		return;
	}
	if (!Result.ParseResult.IsPlan())
	{
		ShowReply(Result.ParseResult.Text);
		return;
	}

	ExecutePlan(Result.RequestId, Result.ParseResult.Plan, Command);
}

void UAIAgentGameStateComponent::ExecutePlan(int32 RequestId, const FAIAgentPlan& Plan, const FPendingCommand& Command)
{
	using namespace AgentWingman::WorldContext;
	using namespace AgentWingman::GameStateComponentPrivate;

	// 화면: 실행하면 Reply, 거부·추월·실행 불가면 이유만 띄운다("가는 중"과 거부 이유가 함께 보이지 않게).
	const TArray<FEntry>& ContextEntries = Command.ContextEntries;

	// 1) 대상 검증: 모든 단계의 TargetId. 실패하면 동료를 건드리지 않는다(이동 중이면 그대로).
	FString Reason;
	if (!ValidatePlanTargets(ContextEntries, Plan, Reason))
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("Plan rejected: Reason=%s (Request %d)"), *Reason, RequestId);
		ShowProblem(Reason);
		return;
	}

	// 2) 단계 처리: 첫 MoveToTarget만(큐는 M3).
	const FStepSelection Selection = SelectSteps(Plan);
	for (const FString& Action : Selection.SkippedActions)
	{
		UE_LOG(LogAgentWingman, Log, TEXT("Skipped (M3 queue): %s (Request %d)"), *Action, RequestId);
	}
	if (Selection.ExecuteIndex == INDEX_NONE)
	{
		UE_LOG(LogAgentWingman, Log, TEXT("Plan not executed: Reason=NoSupportedStep (Request %d)"), RequestId);
		ShowReply(Plan.Reply);
		return;
	}

	// 더 새로운 명령이 이미 이동을 시작했으면 늦게 온 옛 계획으로 덮어쓰지 않는다(M2.3).
	if (AgentWingman::Rules::IsSuperseded(RequestId, LastMoveRequestId))
	{
		UE_LOG(LogAgentWingman, Log, TEXT("Plan not executed: Reason=Superseded By=%d (Request %d)"), LastMoveRequestId, RequestId);
		ShowProblem(TEXT("Superseded"));
		return;
	}

	// 3) 실행기
	AAIController* Wingman = WingmanController.Get();
	UAIAgentActionComponent* Executor = Wingman ? Wingman->FindComponentByClass<UAIAgentActionComponent>() : nullptr;
	if (!Executor)
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("Plan not executed: Reason=NoWingman Controller=%s (Request %d)"), *GetNameSafe(Wingman), RequestId);
		ShowProblem(TEXT("NoWingman"));
		return;
	}

	const FAIAgentPlanStep& Step = Plan.Steps[Selection.ExecuteIndex];
	const FEntry* Target = FindEntry(ContextEntries, Step.TargetId);
	AActor* TargetActor = Target ? Target->Actor.Get() : nullptr;
	if (!TargetActor)
	{
		// 검증 뒤라 오지 않아야 한다. 방어.
		UE_LOG(LogAgentWingman, Warning, TEXT("Plan rejected: Reason=TargetInvalid:%s (Request %d)"), *Step.TargetId, RequestId);
		ShowProblem(TEXT("TargetInvalid:") + Step.TargetId);
		return;
	}

	if (!Executor->ExecuteMove(RequestId, TargetActor, Step.TargetId, Command.ReceivedSeconds, Reason))
	{
		// 이동을 시작하지 못했으므로 LastMoveRequestId는 그대로 둔다.
		UE_LOG(LogAgentWingman, Warning, TEXT("Plan not executed: Reason=%s (Request %d)"), *Reason, RequestId);
		ShowProblem(Reason);
		return;
	}

	LastMoveRequestId = RequestId;
	ShowReply(Plan.Reply);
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
	for (const FEntry& Entry : BuildWorldContext(World->GetFirstPlayerController()))
	{
		const AActor* Actor = Entry.Actor.Get();
		if (!Actor || Entry.Kind == KindPlayer)
		{
			continue;
		}

		const bool bWingman = Entry.Kind == KindWingman;
		const FVector Base = Actor->GetActorLocation();
		const FVector LabelLocation = Base + FVector(0.0, 0.0, bWingman ? 130.0 : 300.0);
		const FColor Color = bWingman ? FColor::Cyan : FColor::Yellow;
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

static FAutoConsoleCommandWithWorld GAgentWingmanShowTargetsCommand(
	TEXT("AgentWingman.Debug.ShowTargets"),
	TEXT("시험용: 거점(CP_n)과 동료(W1)의 ID를 화면에 표시한다. 다시 넣으면 끈다(권한 쪽, Development 전용)."),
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
