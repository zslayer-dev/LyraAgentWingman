// AgentWingman Command 컴포넌트. GameFeatureAction_AddComponents로 컨트롤러에 붙는다(LAS_AgentWingman).
// 명령 진입점: 콘솔 AgentWingman.Command -> 로컬 PlayerController의 이 컴포넌트 -> 권한 쪽에서 GameState 컴포넌트(M2.2) -> 서브시스템.

#pragma once

#include "Components/ControllerComponent.h"
#include "AIAgentCommandComponent.generated.h"

class UAIAgentSpeechComponent;
class UAIAgentVoiceComponent;

UCLASS(Blueprintable, meta=(BlueprintSpawnableComponent))
class UAIAgentCommandComponent : public UControllerComponent
{
	GENERATED_BODY()

public:
	UAIAgentCommandComponent(const FObjectInitializer& ObjectInitializer);

	/**
	 * 플레이어 자연어 명령을 받는다. M2까지는 권한 쪽(Standalone·리슨 서버 호스트)에서만 처리한다.
	 * M6에서 이 함수만 Server_SubmitUserCommand RPC로 바꾼다.
	 * @return 요청 ID. 받지 않았으면 0.
	 */
	int32 SubmitUserCommand(const FString& CommandText);

	/**
	 * 명령이 아닌 말(잡담)을 보낸다(M3.14). 동료는 대답만 하고 하던 행동을 바꾸지 않는다.
	 * @return 요청 ID. 받지 않았으면 0(간격 제한 포함).
	 */
	int32 SubmitUserChat(const FString& Text);

protected:
	int32 Submit(const FString& Text, bool bChat);

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	/** 음성 입력(M3.13). 에셋을 고치지 않으려고 여기서 만들어 같은 컨트롤러에 붙인다. */
	UPROPERTY(Transient)
	TObjectPtr<UAIAgentVoiceComponent> VoiceComponent;

	/** 동료의 음성 대답(M3.14). */
	UPROPERTY(Transient)
	TObjectPtr<UAIAgentSpeechComponent> SpeechComponent;
};
