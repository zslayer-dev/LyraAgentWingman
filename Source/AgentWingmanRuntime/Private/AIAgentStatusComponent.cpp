#include "AIAgentStatusComponent.h"

#include "AIAgentMetrics.h"
#include "AIAgentProviderTypes.h"
#include "AIAgentStatusWidget.h"
#include "AIAgentWorldContext.h"
#include "AIController.h"
#include "AgentWingmanLog.h"
#include "BehaviorTree/BlackboardComponent.h"
#include "BrainComponent.h"
#include "Character/LyraHealthComponent.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "GameplayTagContainer.h"
#include "HAL/IConsoleManager.h"
#include "Net/UnrealNetwork.h"
#include "Teams/LyraTeamSubsystem.h"
#include "TimerManager.h"
#include "UI/IndicatorSystem/IndicatorDescriptor.h"
#include "UI/IndicatorSystem/LyraIndicatorManagerComponent.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(AIAgentStatusComponent)

static TAutoConsoleVariable<bool> CVarAgentWingmanShowSource(
	TEXT("AgentWingman.ShowSource"),
	true,
	TEXT("1이면 동료 머리 위 명령 앞에 누가 정한 행동인지(LLM, 규칙, 저장된 답, 게임 AI)를 붙인다. 0이면 숨긴다."));

namespace AgentWingman::StatusPrivate
{
	/** 교전 조건이 풀린 뒤 표시를 끄기까지(초). */
	constexpr double EngagedLingerSeconds = 1.0;
	/** Lyra 봇 블랙보드(BB_Lyra_Shooter_Bot)의 표적 키. */
	const FName TargetEnemyKey(TEXT("TargetEnemy"));

	constexpr float ProblemDisplaySeconds = 6.f;
	constexpr float DoneDisplaySeconds = 3.f;
	/** 인디케이터 관리자·동료 폰을 다시 보는 간격. */
	constexpr float IndicatorUpdateSeconds = 0.25f;

	constexpr int32 MaxCommandLength = 24;

	/** 캡슐 중심에서 위로(cm)와 화면에서 위로(px). Lyra 이름표보다 위에 오게 한다. */
	constexpr double WorldOffsetZ = 120.0;
	constexpr double ScreenOffsetY = -40.0;

	FString ShortenCommand(const FString& CommandText)
	{
		FString Line = CommandText.TrimStartAndEnd();
		Line.ReplaceInline(TEXT("\r"), TEXT(" "));
		Line.ReplaceInline(TEXT("\n"), TEXT(" "));
		return Line.Len() > MaxCommandLength ? Line.Left(MaxCommandLength) + TEXT("...") : Line;
	}

	/** 아이템의 GetStatTagStackCount(FGameplayTag). export가 없는 클래스라 리플렉션으로 부른다. 함수 모양이 다르면 0. */
	int32 GetItemStat(UObject& Item, const TCHAR* TagName)
	{
		struct FParameters
		{
			FGameplayTag Tag;
			int32 ReturnValue = 0;
		} Parameters;
		UFunction* Function = Item.FindFunction(TEXT("GetStatTagStackCount"));
		Parameters.Tag = FGameplayTag::RequestGameplayTag(TagName, /*ErrorIfNotFound=*/false);
		if (!Function || !Parameters.Tag.IsValid() || Function->NumParms != 2 || Function->ParmsSize != sizeof(FParameters)
			|| Function->ReturnValueOffset != STRUCT_OFFSET(FParameters, ReturnValue) || !CastField<FIntProperty>(Function->GetReturnProperty()))
		{
			return 0;
		}
		Item.ProcessEvent(Function, &Parameters);
		return Parameters.ReturnValue;
	}

	/** 들고 있는 무기의 탄창과 예비 탄약이 모두 비었는지. 무기가 없거나 탄약을 쓰지 않는 무기면 false. */
	bool IsActiveWeaponOutOfAmmo(const AController& Controller)
	{
		// ULyraQuickBarComponent도 export가 없다.
		static const TCHAR* const QuickBarClassPath = TEXT("/Script/LyraGame.LyraQuickBarComponent");
		UClass* QuickBarClass = FindObject<UClass>(nullptr, QuickBarClassPath);
		UActorComponent* QuickBar = QuickBarClass ? Controller.FindComponentByClass(QuickBarClass) : nullptr;
		UFunction* Function = QuickBar ? QuickBar->FindFunction(TEXT("GetActiveSlotItem")) : nullptr;
		if (!Function || Function->NumParms != 1 || Function->ParmsSize != sizeof(UObject*) || !CastField<FObjectProperty>(Function->GetReturnProperty()))
		{
			return false;
		}
		struct { UObject* ReturnValue = nullptr; } Parameters;
		QuickBar->ProcessEvent(Function, &Parameters);
		UObject* Item = Parameters.ReturnValue;
		return Item && GetItemStat(*Item, TEXT("Lyra.ShooterGame.Weapon.MagazineSize")) > 0
			&& GetItemStat(*Item, TEXT("Lyra.ShooterGame.Weapon.MagazineAmmo")) <= 0
			&& GetItemStat(*Item, TEXT("Lyra.ShooterGame.Weapon.SpareAmmo")) <= 0;
	}

	FString DescribeActivity(const FAIAgentWingmanStatus& Status)
	{
		// 탄약이 없으면 싸울 수 없으므로 "교전 중" 대신 보인다.
		const TCHAR* const Fight = Status.bOutOfAmmo ? TEXT(", 탄약 없음") : Status.bEngaged ? TEXT(", 교전 중") : TEXT("");
		const TCHAR* const Ammo = Status.bOutOfAmmo ? TEXT(", 탄약 없음") : TEXT("");
		FString Text;
		switch (Status.Activity)
		{
		case EAIAgentWingmanActivity::Moving: Text = TEXT("이동 중: ") + Status.TargetId + Fight; break;
		case EAIAgentWingmanActivity::Aiming: Text = TEXT("수류탄 조준: ") + Status.TargetId + Ammo; break;
		case EAIAgentWingmanActivity::Approaching: Text = TEXT("던질 곳으로 이동 중: ") + Status.TargetId + Fight; break;
		case EAIAgentWingmanActivity::Holding: Text = FString(TEXT("지키는 중")) + Fight; break;
		case EAIAgentWingmanActivity::FollowMoving:
		case EAIAgentWingmanActivity::FollowStanding: Text = FString(TEXT("따라가는 중")) + Fight; break;
		case EAIAgentWingmanActivity::Done: Text = FString(TEXT("완료")) + Ammo; break;
		case EAIAgentWingmanActivity::Dead: Text = TEXT("쓰러짐"); break;
		case EAIAgentWingmanActivity::Idle:
		default: Text = FString(TEXT("대기 중")) + Ammo; break;
		}
		if (Status.StepCount > 1)
		{
			Text += FString::Printf(TEXT(" (%d/%d)"), Status.StepNumber, Status.StepCount);
		}
		return Text;
	}
}

FString AgentWingman::Status::DescribeReason(const FString& Reason)
{
	// "코드", "코드:세부", "코드(값)" 꼴이다. 세부까지 적은 것을 먼저 찾는다.
	static const TMap<FString, FString> Texts =
	{
		{ TEXT("Failed:Unreachable"), TEXT("갈 수 없는 곳") },
		{ TEXT("Failed:Blocked"), TEXT("길이 막힘") },
		{ TEXT("Failed"), TEXT("길을 찾지 못함") },
		{ TEXT("Timeout"), TEXT("시간 초과") },
		{ TEXT("TargetLost"), TEXT("대상이 사라짐") },
		{ TEXT("PawnLost"), TEXT("움직일 수 없음") },
		{ TEXT("PathBlocked"), TEXT("던질 길이 막힘") },
		{ TEXT("OutOfRange"), TEXT("너무 멂") },
		{ TEXT("TooClose"), TEXT("너무 가까움") },
		{ TEXT("Cooldown"), TEXT("수류탄 준비 중") },
		{ TEXT("NoGrenadeAbility"), TEXT("수류탄 없음") },
		{ TEXT("ActivateFailed"), TEXT("던질 수 없는 상태") },
		{ TEXT("Cancelled"), TEXT("취소됨") },
		{ TEXT("WingmanDead"), TEXT("쓰러져 있음") },
		{ TEXT("NoWingmanPawn"), TEXT("쓰러져 있음") },
		{ TEXT("NoWingman"), TEXT("동료가 없음") },
		{ TEXT("UnknownTarget"), TEXT("모르는 대상") },
		{ TEXT("TargetIsSelf"), TEXT("자신은 대상이 아님") },
		{ TEXT("TargetInvalid"), TEXT("없는 대상") },
		{ TEXT("UnsupportedStep"), TEXT("할 수 없는 행동") },
		{ TEXT("AbilityNotAllowed"), TEXT("쓸 수 없는 능력") },
		{ TEXT("AbilityNeedsTarget"), TEXT("대상이 필요함") },
		{ TEXT("HoldNeedsDuration"), TEXT("지킬 시간이 필요함") },
		{ TEXT("FollowNeedsPlayer"), TEXT("플레이어만 따라갈 수 있음") },
		{ TEXT("FollowNotLast"), TEXT("따라가기는 마지막에만 됨") },
		{ TEXT("ConnectionError"), TEXT("AI 연결 실패") },
		{ TEXT("TimedOut"), TEXT("AI 응답 시간 초과") },
		{ TEXT("HttpStatus"), TEXT("AI 서버 오류") },
		{ TEXT("ParseFailed"), TEXT("AI 답을 이해 못 함") },
		{ TEXT("MissingApiKey"), TEXT("API 키 없음") },
		{ TEXT("CloudBlocked"), TEXT("외부 전송 꺼짐") },
		{ TEXT("NoRecording"), TEXT("저장된 답 없음") },
	};

	if (const FString* Text = Texts.Find(Reason))
	{
		return *Text;
	}
	int32 End = Reason.Len();
	int32 Found = INDEX_NONE;
	if (Reason.FindChar(TEXT(':'), Found))
	{
		End = FMath::Min(End, Found);
	}
	if (Reason.FindChar(TEXT('('), Found))
	{
		End = FMath::Min(End, Found);
	}
	const FString* Text = Texts.Find(Reason.Left(End));
	return Text ? *Text : Reason;
}

FAIAgentCommandSource AgentWingman::Status::MakeSource(const FString& ProviderLabel)
{
	FAIAgentCommandSource Source;
	if (ProviderLabel.IsEmpty())
	{
		return Source;
	}
	if (ProviderLabel == AgentWingman::Metrics::RuleProviderName)
	{
		Source.Kind = EAIAgentSourceKind::Rule;
	}
	else if (ProviderLabel == AgentWingman::Metrics::DebugProviderName)
	{
		Source.Kind = EAIAgentSourceKind::Debug;
	}
	else if (ProviderLabel == AgentWingman::Metrics::MockProviderName)
	{
		Source.Kind = EAIAgentSourceKind::Recording;
	}
	else
	{
		Source.Kind = EAIAgentSourceKind::LLM;
		Source.Provider = ProviderLabel;
	}
	return Source;
}

FAIAgentCommandSource AgentWingman::Status::MakeSource(const FAIAgentProviderResult& Result)
{
	FAIAgentCommandSource Source = MakeSource(Result.Provider);
	if (Source.Kind == EAIAgentSourceKind::LLM)
	{
		Source.Seconds = Result.ElapsedSeconds;
	}
	else if (Source.Kind == EAIAgentSourceKind::Recording)
	{
		// 시간은 넣지 않는다. 지금 걸린 시간으로 오해할 수 있다.
		Source.Provider = Result.RecordedProfile;
	}
	return Source;
}

FString AgentWingman::Status::DescribeSource(const FAIAgentCommandSource& Source)
{
	const TCHAR* Name = TEXT("");
	switch (Source.Kind)
	{
	case EAIAgentSourceKind::LLM: Name = TEXT("LLM"); break;
	case EAIAgentSourceKind::Rule: Name = TEXT("규칙"); break;
	case EAIAgentSourceKind::Recording: Name = TEXT("저장된 답"); break;
	case EAIAgentSourceKind::Debug: Name = TEXT("시험"); break;
	case EAIAgentSourceKind::GameAI: Name = TEXT("게임 AI"); break;
	case EAIAgentSourceKind::None:
	default: return FString();
	}
	FString Text = Name;
	if (!Source.Provider.IsEmpty())
	{
		Text += TEXT(" · ") + Source.Provider;
	}
	if (Source.Seconds > 0.f)
	{
		Text += FString::Printf(TEXT(" %.1f초"), Source.Seconds);
	}
	return FString::Printf(TEXT("[%s]"), *Text);
}

AgentWingman::Status::FDisplay AgentWingman::Status::MakeDisplay(const FAIAgentWingmanStatus& Status, bool bShowSource)
{
	using namespace AgentWingman::StatusPrivate;

	FDisplay Result;
	FAIAgentCommandSource Source;
	const bool bBusy = Status.Activity == EAIAgentWingmanActivity::Moving || Status.Activity == EAIAgentWingmanActivity::Aiming
		|| Status.Activity == EAIAgentWingmanActivity::Holding || Status.Activity == EAIAgentWingmanActivity::FollowMoving
		|| Status.Activity == EAIAgentWingmanActivity::FollowStanding || Status.Activity == EAIAgentWingmanActivity::Approaching;

	if (Status.Activity == EAIAgentWingmanActivity::Dead)
	{
		Result.State = DescribeActivity(Status);
		Result.Tone = ETone::Problem;
	}
	else if (!Status.ProblemReason.IsEmpty())
	{
		Result.Command = ShortenCommand(Status.ProblemCommand);
		Source = Status.ProblemSource;
		Result.State = TEXT("실패: ") + DescribeReason(Status.ProblemReason);
		Result.Tone = ETone::Problem;
	}
	else if (!Status.ThinkingCommand.IsEmpty())
	{
		// 앞 명령을 하는 중이면 그것도 함께 보인다.
		Result.Command = ShortenCommand(Status.ThinkingCommand);
		Source = Status.ThinkingSource;
		if (bBusy)
		{
			Result.State = FString::Printf(TEXT("생각 중... (%s)"), *DescribeActivity(Status));
		}
		else
		{
			Result.State = Status.bOutOfAmmo ? TEXT("생각 중... (탄약 없음)")
				: Status.Activity == EAIAgentWingmanActivity::Idle && Status.bEngaged ? TEXT("생각 중... (교전 중)") : TEXT("생각 중...");
		}
		Result.Tone = ETone::Busy;
	}
	else if (Status.Activity == EAIAgentWingmanActivity::Idle && Status.bEngaged && !Status.bOutOfAmmo)
	{
		// 받은 명령이 없다. 스스로 싸우는 중이다.
		Source.Kind = EAIAgentSourceKind::GameAI;
		Result.State = TEXT("자동 방어: 교전 중");
		Result.Tone = ETone::Busy;
	}
	else
	{
		Result.Command = ShortenCommand(Status.CommandText);
		Source = Status.CommandSource;
		Result.State = DescribeActivity(Status);
		Result.Tone = bBusy ? ETone::Busy : ETone::Normal;
	}
	if (bShowSource)
	{
		Result.Source = DescribeSource(Source);
		Result.SourceKind = Source.Kind;
	}
	return Result;
}

UAIAgentStatusComponent::UAIAgentStatusComponent(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	SetIsReplicatedByDefault(true);
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickInterval = AgentWingman::StatusPrivate::IndicatorUpdateSeconds;
}

void UAIAgentStatusComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ThisClass, Status);
}

bool UAIAgentStatusComponent::HasOwnerAuthority() const
{
	const AActor* Owner = GetOwner();
	return Owner && Owner->HasAuthority();
}

APlayerState* UAIAgentStatusComponent::GetOwnerPlayerState() const
{
	return Cast<APlayerState>(GetOwner());
}

void UAIAgentStatusComponent::BeginPlay()
{
	Super::BeginPlay();

	APlayerState* PlayerState = GetOwnerPlayerState();
	if (HasOwnerAuthority() && PlayerState)
	{
		PlayerState->OnPawnSet.AddDynamic(this, &ThisClass::HandlePawnSet);
		BindPawnDeath(PlayerState->GetPawn());
	}
	RefreshDisplay();
}

void UAIAgentStatusComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	RemoveIndicator();
	UnbindPawnDeath();
	if (APlayerState* PlayerState = GetOwnerPlayerState())
	{
		PlayerState->OnPawnSet.RemoveDynamic(this, &ThisClass::HandlePawnSet);
	}
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearAllTimersForObject(this);
	}

	Super::EndPlay(EndPlayReason);
}

void UAIAgentStatusComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (HasOwnerAuthority())
	{
		UpdateEngaged();
		UpdateAmmo();
	}
	// 콘솔 변수 ShowSource가 바뀐 것도 여기서 반영된다. 달라진 것이 없으면 아무것도 하지 않는다.
	RefreshDisplay();
	UpdateIndicator();
}

// ---------------------------------------------------------------------------
// 상태(권한 쪽)
// ---------------------------------------------------------------------------

void UAIAgentStatusComponent::SetThinking(const FString& CommandText, const FAIAgentCommandSource& Source)
{
	if (!HasOwnerAuthority())
	{
		return;
	}
	if (!CommandText.IsEmpty() && !Status.ThinkingCommand.Equals(CommandText, ESearchCase::CaseSensitive))
	{
		// 새 명령을 받았으면 앞 명령의 실패는 그만 보인다.
		ClearProblem();
	}
	Status.ThinkingCommand = CommandText;
	Status.ThinkingSource = CommandText.IsEmpty() ? FAIAgentCommandSource() : Source;
	RefreshDisplay();
}

void UAIAgentStatusComponent::SetActivity(const FString& CommandText, const FAIAgentCommandSource& Source, EAIAgentWingmanActivity Activity, const FString& TargetId, int32 StepNumber, int32 StepCount, bool bKeepProblem)
{
	if (!HasOwnerAuthority() || Status.Activity == EAIAgentWingmanActivity::Dead)
	{
		return;
	}
	if (!bKeepProblem)
	{
		ClearProblem();
	}
	Status.CommandText = CommandText;
	Status.CommandSource = Source;
	Status.Activity = Activity;
	if (Activity == EAIAgentWingmanActivity::Aiming)
	{
		// 조준 중에는 BT가 멈춰 있어 싸우지 않는다. 늦게 끄지 않고 바로 끈다.
		Status.bEngaged = false;
	}
	Status.TargetId = TargetId;
	Status.StepNumber = StepNumber;
	Status.StepCount = StepCount;
	RefreshDisplay();
}

void UAIAgentStatusComponent::FinishWork(bool bSuccess, bool bHolding)
{
	if (!HasOwnerAuthority() || Status.Activity == EAIAgentWingmanActivity::Dead)
	{
		return;
	}
	Status.StepNumber = 0;
	Status.StepCount = 0;
	Status.TargetId.Reset();
	if (bSuccess && bHolding)
	{
		Status.Activity = EAIAgentWingmanActivity::Holding;
	}
	else if (bSuccess)
	{
		// 투척은 한 프레임에 끝나므로 잠깐 보여 준다.
		Status.Activity = EAIAgentWingmanActivity::Done;
		if (UWorld* World = GetWorld())
		{
			World->GetTimerManager().SetTimer(DoneTimerHandle, FTimerDelegate::CreateUObject(this, &ThisClass::ClearDone),
				AgentWingman::StatusPrivate::DoneDisplaySeconds, false);
		}
	}
	else
	{
		Status.Activity = EAIAgentWingmanActivity::Idle;
		ClearCommand();
	}
	RefreshDisplay();
}

void UAIAgentStatusComponent::ReportProblem(const FString& CommandText, const FAIAgentCommandSource& Source, const FString& Reason)
{
	if (!HasOwnerAuthority())
	{
		return;
	}
	Status.ProblemCommand = CommandText;
	Status.ProblemSource = Source;
	Status.ProblemReason = Reason;
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().SetTimer(ProblemTimerHandle, FTimerDelegate::CreateWeakLambda(this, [this]()
		{
			ClearProblem();
			RefreshDisplay();
		}), AgentWingman::StatusPrivate::ProblemDisplaySeconds, false);
	}
	RefreshDisplay();
}

void UAIAgentStatusComponent::ClearCommand()
{
	Status.CommandText.Reset();
	Status.CommandSource = FAIAgentCommandSource();
}

void UAIAgentStatusComponent::ClearProblem()
{
	Status.ProblemSource = FAIAgentCommandSource();
	Status.ProblemCommand.Reset();
	Status.ProblemReason.Reset();
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(ProblemTimerHandle);
	}
}

void UAIAgentStatusComponent::ClearDone()
{
	// 그 사이 새 단계가 시작됐거나 죽었으면 그대로 둔다.
	if (Status.Activity == EAIAgentWingmanActivity::Done)
	{
		Status.Activity = EAIAgentWingmanActivity::Idle;
		ClearCommand();
		RefreshDisplay();
	}
}

const AAIController* UAIAgentStatusComponent::GetWingmanController() const
{
	const APlayerState* PlayerState = GetOwnerPlayerState();
	return PlayerState ? Cast<AAIController>(PlayerState->GetOwner()) : nullptr;
}

bool UAIAgentStatusComponent::IsEngagingEnemy() const
{
	const AAIController* Controller = GetWingmanController();
	const UBlackboardComponent* Blackboard = Controller && Controller->GetPawn() ? Controller->GetBlackboardComponent() : nullptr;
	const AActor* Enemy = Blackboard ? Cast<AActor>(Blackboard->GetValueAsObject(AgentWingman::StatusPrivate::TargetEnemyKey)) : nullptr;
	// 표적만 있고 포커스가 없으면 싸우는 중이 아니다: 포커스는 사격이 허용된 가지(BTS_SetFocus)만 건다.
	return AgentWingman::WorldContext::IsActorUsableTarget(Enemy) && Controller->GetFocusActorForPriority(EAIFocusPriority::Gameplay) == Enemy;
}

void UAIAgentStatusComponent::UpdateEngaged()
{
	const UWorld* World = GetWorld();
	const AAIController* Controller = GetWingmanController();
	const UBrainComponent* Brain = Controller ? Controller->GetBrainComponent() : nullptr;
	// 방어 BT가 멈춰 있으면(투척, FightWhileMoving 0의 이동) 싸우지 않는다.
	const bool bCanFight = Status.Activity != EAIAgentWingmanActivity::Aiming && Status.Activity != EAIAgentWingmanActivity::Dead
		&& Brain && Brain->IsRunning();
	if (!World || !bCanFight)
	{
		Status.bEngaged = false;
		return;
	}
	if (IsEngagingEnemy())
	{
		LastEngagedSeconds = World->GetTimeSeconds();
		Status.bEngaged = true;
	}
	else if (World->GetTimeSeconds() - LastEngagedSeconds >= AgentWingman::StatusPrivate::EngagedLingerSeconds)
	{
		Status.bEngaged = false;
	}
}

void UAIAgentStatusComponent::UpdateAmmo()
{
	const AAIController* Controller = GetWingmanController();
	Status.bOutOfAmmo = Status.Activity != EAIAgentWingmanActivity::Dead && Controller && Controller->GetPawn()
		&& AgentWingman::StatusPrivate::IsActiveWeaponOutOfAmmo(*Controller);
}

void UAIAgentStatusComponent::BindPawnDeath(APawn* Pawn)
{
	UnbindPawnDeath();
	if (ULyraHealthComponent* Health = Pawn ? ULyraHealthComponent::FindHealthComponent(Pawn) : nullptr)
	{
		Health->OnDeathStarted.AddDynamic(this, &ThisClass::HandleDeathStarted);
		BoundHealthComponent = Health;
	}
}

void UAIAgentStatusComponent::UnbindPawnDeath()
{
	if (ULyraHealthComponent* Health = BoundHealthComponent.Get())
	{
		Health->OnDeathStarted.RemoveDynamic(this, &ThisClass::HandleDeathStarted);
	}
	BoundHealthComponent.Reset();
}

void UAIAgentStatusComponent::HandlePawnSet(APlayerState* Player, APawn* NewPawn, APawn* OldPawn)
{
	// 폰이 떨어졌으면(nullptr) 연결만 끊는다.
	BindPawnDeath(NewPawn);
	if (NewPawn && Status.Activity == EAIAgentWingmanActivity::Dead)
	{
		Status.Activity = EAIAgentWingmanActivity::Idle;
		RefreshDisplay();
	}
}

void UAIAgentStatusComponent::HandleDeathStarted(AActor* OwningActor)
{
	ClearProblem();
	Status.Activity = EAIAgentWingmanActivity::Dead;
	Status.bEngaged = false;
	Status.bOutOfAmmo = false;
	ClearCommand();
	Status.TargetId.Reset();
	Status.StepNumber = 0;
	Status.StepCount = 0;
	RefreshDisplay();
}

// ---------------------------------------------------------------------------
// 화면
// ---------------------------------------------------------------------------

void UAIAgentStatusComponent::OnRep_Status()
{
	RefreshDisplay();
}

void UAIAgentStatusComponent::RefreshDisplay()
{
	AgentWingman::Status::FDisplay NewDisplay = AgentWingman::Status::MakeDisplay(Status, CVarAgentWingmanShowSource.GetValueOnGameThread());
	if (NewDisplay == Display)
	{
		return;
	}
	const bool bSourceChanged = !NewDisplay.HasSameSource(Display);
	const bool bLinesChanged = !NewDisplay.HasSameLines(Display);
	Display = MoveTemp(NewDisplay);
	// 출처는 따로 남긴다. 두 줄의 로그 모양은 그대로 둔다.
	if (bSourceChanged)
	{
		UE_LOG(LogAgentWingman, Log, TEXT("Status source: %s"), Display.Source.IsEmpty() ? TEXT("(none)") : *Display.Source);
	}
	if (bLinesChanged)
	{
		UE_LOG(LogAgentWingman, Log, TEXT("Status shown: \"%s\" | %s"), *Display.Command, *Display.State);
	}
	OnDisplayChanged.Broadcast();
}

void UAIAgentStatusComponent::UpdateIndicator()
{
	UWorld* World = GetWorld();
	if (!World || World->GetNetMode() == NM_DedicatedServer)
	{
		return;
	}

	APlayerState* PlayerState = GetOwnerPlayerState();
	const UGameInstance* GameInstance = World->GetGameInstance();
	APlayerController* LocalPlayer = GameInstance ? GameInstance->GetFirstLocalPlayerController(World) : nullptr;
	const ULyraTeamSubsystem* Teams = World->GetSubsystem<ULyraTeamSubsystem>();
	const bool bSameTeam = PlayerState && LocalPlayer && Teams
		&& Teams->CompareTeams(LocalPlayer, PlayerState) == ELyraTeamComparison::OnSameTeam;
	ULyraIndicatorManagerComponent* Manager = bSameTeam ? ULyraIndicatorManagerComponent::GetComponent(LocalPlayer) : nullptr;
	if (!Manager)
	{
		RemoveIndicator();
		return;
	}

	const APawn* Pawn = PlayerState->GetPawn();
	USceneComponent* Anchor = Pawn ? Pawn->GetRootComponent() : nullptr;
	if (Indicator && IndicatorManager.Get() == Manager)
	{
		// 폰이 없는 동안(리스폰 대기)은 앵커가 없어 숨는다.
		Indicator->SetSceneComponent(Anchor);
		return;
	}

	RemoveIndicator();
	Indicator = NewObject<UIndicatorDescriptor>(this);
	Indicator->SetDataObject(this);
	Indicator->SetSceneComponent(Anchor);
	Indicator->SetIndicatorClass(TSoftClassPtr<UUserWidget>(UAIAgentStatusWidget::StaticClass()));
	Indicator->SetProjectionMode(EActorCanvasProjectionMode::ComponentPoint);
	Indicator->SetWorldPositionOffset(FVector(0.0, 0.0, AgentWingman::StatusPrivate::WorldOffsetZ));
	Indicator->SetScreenSpaceOffset(FVector2D(0.0, AgentWingman::StatusPrivate::ScreenOffsetY));
	Indicator->SetHAlign(HAlign_Center);
	Indicator->SetVAlign(VAlign_Bottom);
	Indicator->SetClampToScreen(true);
	// 화살표는 켜지 않는다. Lyra HUD의 인디케이터 레이어에 화살표 그림이 없어 흰 네모로 나온다(2026-12-27 확인).
	Manager->AddIndicator(Indicator);
	IndicatorManager = Manager;
	UE_LOG(LogAgentWingman, Log, TEXT("Status indicator added: Player=%s Pawn=%s"), *GetNameSafe(LocalPlayer), *GetNameSafe(Pawn));
}

void UAIAgentStatusComponent::RemoveIndicator()
{
	ULyraIndicatorManagerComponent* Manager = IndicatorManager.Get();
	if (Indicator && Manager)
	{
		Manager->RemoveIndicator(Indicator);
	}
	Indicator = nullptr;
	IndicatorManager.Reset();
}
