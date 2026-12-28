// 동료 상태(M3.7). 지금 어떤 명령을 받아 무엇을 하는지를 변수 하나(FAIAgentWingmanStatus)로 들고, 화면은 이 값만 본다.
// 권한 쪽이 동료의 PlayerState에 런타임으로 붙인다(UAIAgentGameStateComponent::SpawnWingman). AI 컨트롤러는 클라이언트에 없고, 폰은 죽으면 사라지기 때문이다.
// 값을 쓰는 것은 권한 쪽뿐이고 복제된다. 리슨 서버·클라이언트 확인은 M6.
// 표시는 Lyra 인디케이터로 한다: 머리 위에 띄우고, 화면 밖이면 가장자리에 붙인다. 같은 팀의 로컬 플레이어에게만 보인다.

#pragma once

#include "Components/ActorComponent.h"
#include "AIAgentStatusComponent.generated.h"

class AAIController;
class AActor;
class APawn;
class APlayerState;
class UIndicatorDescriptor;
class ULyraHealthComponent;
class ULyraIndicatorManagerComponent;
struct FAIAgentProviderResult;

/** 동료가 지금 하는 일. */
UENUM()
enum class EAIAgentWingmanActivity : uint8
{
	/** 받은 명령이 없다(방어 BT가 돈다). */
	Idle,
	Moving,
	Aiming,
	/** 자리를 지킨다. 마지막 단계면 큐가 끝난 뒤에도 새 명령까지 남는다. */
	Holding,
	/** 명령을 모두 끝냈다. 잠깐 보인 뒤 Idle. */
	Done,
	Dead,
	/** 플레이어를 따라다닌다(M3.8): 이동 중 / 서 있음. */
	FollowMoving,
	FollowStanding,
	/** 수류탄을 던질 수 있는 곳으로 다가간다(M3.15). */
	Approaching,
};

/** 행동을 정한 쪽(M3.6). */
UENUM()
enum class EAIAgentSourceKind : uint8
{
	None,
	LLM,
	Rule,
	/** 녹화 재생(Mock). */
	Recording,
	/** 콘솔 AgentWingman.Debug.Plan. */
	Debug,
	/** 명령 없이 방어 BT가 스스로. 상태에 저장하지 않고 화면 글자를 만들 때만 쓴다. */
	GameAI,
};

/** 명령 하나의 출처. */
USTRUCT()
struct FAIAgentCommandSource
{
	GENERATED_BODY()

	UPROPERTY()
	EAIAgentSourceKind Kind = EAIAgentSourceKind::None;

	/** LLM이면 프로필 이름, 녹화면 녹화 당시의 프로필 이름(응답 전에는 비어 있다). */
	UPROPERTY()
	FString Provider;

	/** LLM 응답 시간(초). 0이면 아직 답이 없거나 요청이 나가지 않았다. */
	UPROPERTY()
	float Seconds = 0.f;
};

USTRUCT()
struct FAIAgentWingmanStatus
{
	GENERATED_BODY()

	/** 실행 중인 명령의 원문. */
	UPROPERTY()
	FString CommandText;

	UPROPERTY()
	FAIAgentCommandSource CommandSource;

	UPROPERTY()
	EAIAgentWingmanActivity Activity = EAIAgentWingmanActivity::Idle;

	UPROPERTY()
	FString TargetId;

	/** 단계 번호(1부터)와 전체 수. 큐가 끝나면 0. */
	UPROPERTY()
	int32 StepNumber = 0;

	UPROPERTY()
	int32 StepCount = 0;

	/** 공급자 응답을 기다리는 명령. 비어 있으면 기다리는 것이 없다. */
	UPROPERTY()
	FString ThinkingCommand;

	UPROPERTY()
	FAIAgentCommandSource ThinkingSource;

	/** 방금 실패하거나 거절된 명령과 이유 코드(로그의 Reason 그대로). 잠깐 보인 뒤 비운다. */
	UPROPERTY()
	FString ProblemCommand;

	UPROPERTY()
	FString ProblemReason;

	UPROPERTY()
	FAIAgentCommandSource ProblemSource;

	/** 방어 BT가 적을 겨누고 있다(M3.6). 총알이 나가는 순간만이 아니라 재장전 중에도 true. */
	UPROPERTY()
	bool bEngaged = false;

	/** 들고 있는 무기의 탄창과 예비 탄약이 모두 비었다(M3.11). */
	UPROPERTY()
	bool bOutOfAmmo = false;
};

namespace AgentWingman::Status
{
	enum class ETone : uint8 { Normal, Busy, Problem };

	/** 화면에 띄울 두 줄. */
	struct FDisplay
	{
		/** 명령 앞에 붙는 출처. 예: "[LLM · Gemini 0.7초]". 없거나 껐으면 빈 문자열. */
		FString Source;
		EAIAgentSourceKind SourceKind = EAIAgentSourceKind::None;
		/** 명령 원문(줄임). 없으면 빈 문자열. */
		FString Command;
		FString State;
		ETone Tone = ETone::Normal;

		bool operator==(const FDisplay& Other) const
		{
			return HasSameSource(Other) && HasSameLines(Other);
		}
		bool HasSameSource(const FDisplay& Other) const
		{
			return Source.Equals(Other.Source, ESearchCase::CaseSensitive) && SourceKind == Other.SourceKind;
		}
		bool HasSameLines(const FDisplay& Other) const
		{
			return Command.Equals(Other.Command, ESearchCase::CaseSensitive) && State.Equals(Other.State, ESearchCase::CaseSensitive) && Tone == Other.Tone;
		}
	};

	/** 이유 코드를 짧은 한국어로 바꾼다. 모르는 코드는 그대로 돌려준다. */
	AGENTWINGMANRUNTIME_API FString DescribeReason(const FString& Reason);

	/** 공급자 이름(로그의 Provider= 값)을 출처로 바꾼다. 빈 이름이면 None. */
	AGENTWINGMANRUNTIME_API FAIAgentCommandSource MakeSource(const FString& ProviderLabel);
	/** 결과의 출처. LLM이면 응답 시간, 녹화면 원래 공급자를 함께 담는다. */
	AGENTWINGMANRUNTIME_API FAIAgentCommandSource MakeSource(const FAIAgentProviderResult& Result);

	AGENTWINGMANRUNTIME_API FString DescribeSource(const FAIAgentCommandSource& Source);

	/** 우선순위: 쓰러짐 > 실패 > 생각 중 > 하는 일. 출처는 화면에 보이는 명령의 것이다. */
	AGENTWINGMANRUNTIME_API FDisplay MakeDisplay(const FAIAgentWingmanStatus& Status, bool bShowSource = true);
}

DECLARE_MULTICAST_DELEGATE(FAIAgentStatusDisplayChanged);

UCLASS()
class UAIAgentStatusComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UAIAgentStatusComponent(const FObjectInitializer& ObjectInitializer);

	// 권한 쪽 ----------------------------------------------------------------
	/** 응답을 기다리는 명령을 바꾼다. 빈 문자열이면 기다리는 것이 없다. */
	void SetThinking(const FString& CommandText, const FAIAgentCommandSource& Source);
	/** 단계가 시작됐거나 같은 단계에서 하는 일이 바뀌었다(이동 -> 지키기, 따라가다 출발·정지). bKeepProblem이면 잠깐 보이는 실패 표시를 지우지 않는다. */
	void SetActivity(const FString& CommandText, const FAIAgentCommandSource& Source, EAIAgentWingmanActivity Activity, const FString& TargetId, int32 StepNumber, int32 StepCount, bool bKeepProblem = false);
	/** 큐가 끝났다. bHolding이면 새 명령까지 "지키는 중"으로 남는다. */
	void FinishWork(bool bSuccess, bool bHolding);
	/** 명령이 실패하거나 거절됐다. 하던 일은 바꾸지 않는다. */
	void ReportProblem(const FString& CommandText, const FAIAgentCommandSource& Source, const FString& Reason);

	// 화면 쪽 ----------------------------------------------------------------
	const AgentWingman::Status::FDisplay& GetDisplay() const { return Display; }
	FAIAgentStatusDisplayChanged OnDisplayChanged;

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	bool HasOwnerAuthority() const;
	APlayerState* GetOwnerPlayerState() const;

	/** 실행 중인 명령과 출처를 함께 비운다. */
	void ClearCommand();
	void ClearProblem();
	void ClearDone();

	/** 동료의 컨트롤러. 권한 쪽에만 있다. */
	const AAIController* GetWingmanController() const;
	/** 방어 BT가 살아 있는 적에게 포커스를 걸고 있는지. */
	bool IsEngagingEnemy() const;
	/** 틱마다 교전 여부를 상태에 적는다. 풀리면 잠깐 뒤에 끈다(표적이 끊겼다 이어질 때 깜빡이지 않게). */
	void UpdateEngaged();
	/** 틱마다 탄약이 떨어졌는지 상태에 적는다. */
	void UpdateAmmo();

	void BindPawnDeath(APawn* Pawn);
	void UnbindPawnDeath();

	UFUNCTION()
	void HandlePawnSet(APlayerState* Player, APawn* NewPawn, APawn* OldPawn);

	UFUNCTION()
	void HandleDeathStarted(AActor* OwningActor);

	UFUNCTION()
	void OnRep_Status();

	/** 두 줄을 다시 만들고, 달라졌으면 로그를 남기고 알린다. */
	void RefreshDisplay();

	/** 로컬 플레이어의 인디케이터 관리자에 등록하고, 동료 폰이 바뀌면 따라간다. */
	void UpdateIndicator();
	void RemoveIndicator();

	UPROPERTY(ReplicatedUsing = OnRep_Status)
	FAIAgentWingmanStatus Status;

	AgentWingman::Status::FDisplay Display;

	/** 마지막으로 교전 중이었던 월드 시각. */
	double LastEngagedSeconds = 0.0;

	FTimerHandle ProblemTimerHandle;
	FTimerHandle DoneTimerHandle;
	TWeakObjectPtr<ULyraHealthComponent> BoundHealthComponent;

	UPROPERTY(Transient)
	TObjectPtr<UIndicatorDescriptor> Indicator;
	TWeakObjectPtr<ULyraIndicatorManagerComponent> IndicatorManager;
};
