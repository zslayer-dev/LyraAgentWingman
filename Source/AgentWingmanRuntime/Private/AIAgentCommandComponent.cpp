#include "AIAgentCommandComponent.h"
#include "AIAgentGameStateComponent.h"
#include "AIAgentSpeechComponent.h"
#include "AIAgentVoiceComponent.h"
#include "AgentWingmanLog.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(AIAgentCommandComponent)

UAIAgentCommandComponent::UAIAgentCommandComponent(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
}

void UAIAgentCommandComponent::BeginPlay()
{
	Super::BeginPlay();

	// M0 확인용: 어느 컨트롤러에 붙었는지, 권한 쪽인지 찍는다.
	const AActor* Owner = GetOwner();
	UE_LOG(LogAgentWingman, Log, TEXT("AIAgentCommandComponent BeginPlay: Owner=%s HasAuthority=%d"),
		*GetNameSafe(Owner), Owner ? Owner->HasAuthority() : 0);

	if (APlayerController* PlayerController = GetController<APlayerController>())
	{
		// 이 PC의 플레이어인지는 음성 컴포넌트가 매 프레임 본다(여기서는 아직 정해지지 않았을 수 있다).
		VoiceComponent = NewObject<UAIAgentVoiceComponent>(PlayerController, TEXT("AIAgentVoiceComponent"), RF_Transient);
		VoiceComponent->RegisterComponent();
		SpeechComponent = NewObject<UAIAgentSpeechComponent>(PlayerController, TEXT("AIAgentSpeechComponent"), RF_Transient);
		SpeechComponent->RegisterComponent();
	}
}

void UAIAgentCommandComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (VoiceComponent)
	{
		VoiceComponent->DestroyComponent();
		VoiceComponent = nullptr;
	}
	if (SpeechComponent)
	{
		SpeechComponent->DestroyComponent();
		SpeechComponent = nullptr;
	}
	Super::EndPlay(EndPlayReason);
}

int32 UAIAgentCommandComponent::SubmitUserCommand(const FString& CommandText)
{
	return Submit(CommandText, false);
}

int32 UAIAgentCommandComponent::SubmitUserChat(const FString& Text)
{
	return Submit(Text, true);
}

int32 UAIAgentCommandComponent::Submit(const FString& CommandText, bool bChat)
{
	const FString Trimmed = CommandText.TrimStartAndEnd();
	if (Trimmed.IsEmpty())
	{
		UE_LOG(LogAgentWingman, Log, TEXT("Command ignored: empty text"));
		return 0;
	}

	// 실행·요청은 권한 쪽에서만. 클라이언트 경로는 M6에서 RPC로 만든다.
	if (!HasAuthority())
	{
		UE_LOG(LogAgentWingman, Log, TEXT("Command ignored: not authority"));
		return 0;
	}

	// 요청 상태는 경험 한정 GameState 컴포넌트가 든다(M2.2). 서브시스템은 그 컴포넌트가 부른다.
	const UWorld* World = GetWorld();
	const AGameStateBase* GameState = World ? World->GetGameState() : nullptr;
	UAIAgentGameStateComponent* GameStateComponent = GameState ? GameState->FindComponentByClass<UAIAgentGameStateComponent>() : nullptr;
	if (!GameStateComponent)
	{
		UE_LOG(LogAgentWingman, Warning, TEXT("Command ignored: no AIAgentGameStateComponent"));
		return 0;
	}

	if (bChat)
	{
		return GameStateComponent->SubmitChat(Trimmed, GetController<AController>());
	}
	UE_LOG(LogAgentWingman, Log, TEXT("Command received: Text=\"%s\""), *Trimmed);
	return GameStateComponent->SubmitCommand(Trimmed, GetController<AController>());
}

// 콘솔: AgentWingman.Command <자연어>. 인자는 공백으로 다시 이어 붙인다(따옴표로 감싸도 되고 안 감싸도 됨).
// 에디터 출력 로그 콘솔은 PIE 중이면 PlayWorld로 실행한다(FConsoleCommandExecutor.cpp:94~98).
static FAutoConsoleCommandWithWorldAndArgs GAgentWingmanCommandCommand(
	TEXT("AgentWingman.Command"),
	TEXT("AI 동료에게 자연어 명령을 보낸다. 예: AgentWingman.Command \"follow me\""),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		const FString CommandText = FString::Join(Args, TEXT(" "));

		const UGameInstance* GameInstance = World ? World->GetGameInstance() : nullptr;
		APlayerController* PlayerController = GameInstance ? GameInstance->GetFirstLocalPlayerController(World) : nullptr;
		UAIAgentCommandComponent* CommandComponent = PlayerController ? PlayerController->FindComponentByClass<UAIAgentCommandComponent>() : nullptr;
		if (!CommandComponent)
		{
			// 바닐라 경험(ActionSet 없음)이면 컴포넌트가 붙지 않는다.
			UE_LOG(LogAgentWingman, Log, TEXT("Command ignored: no AIAgentCommandComponent"));
			return;
		}

		CommandComponent->SubmitUserCommand(CommandText);
	}));

// 콘솔: AgentWingman.Chat <말>. 마이크 없이 잡담을 확인할 때 쓴다.
static FAutoConsoleCommandWithWorldAndArgs GAgentWingmanChatCommand(
	TEXT("AgentWingman.Chat"),
	TEXT("AI 동료에게 명령이 아닌 말을 건다. 동료는 대답만 하고 움직이지 않는다. 예: AgentWingman.Chat 오늘 잘하자"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		const UGameInstance* GameInstance = World ? World->GetGameInstance() : nullptr;
		APlayerController* PlayerController = GameInstance ? GameInstance->GetFirstLocalPlayerController(World) : nullptr;
		if (UAIAgentCommandComponent* CommandComponent = PlayerController ? PlayerController->FindComponentByClass<UAIAgentCommandComponent>() : nullptr)
		{
			CommandComponent->SubmitUserChat(FString::Join(Args, TEXT(" ")));
		}
	}));
