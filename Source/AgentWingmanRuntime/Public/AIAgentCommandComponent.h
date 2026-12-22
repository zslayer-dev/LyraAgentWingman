// AgentWingman Command 컴포넌트. GameFeatureAction_AddComponents로 컨트롤러에 붙는다(LAS_AgentWingman).
// 명령 진입점: 콘솔 AgentWingman.Command -> 로컬 PlayerController의 이 컴포넌트 -> 권한 쪽에서 GameState 컴포넌트(M2.2) -> 서브시스템.

#pragma once

#include "Components/ControllerComponent.h"
#include "AIAgentCommandComponent.generated.h"

UCLASS(Blueprintable, meta=(BlueprintSpawnableComponent))
class UAIAgentCommandComponent : public UControllerComponent
{
	GENERATED_BODY()

public:
	UAIAgentCommandComponent(const FObjectInitializer& ObjectInitializer);

	/**
	 * 플레이어 자연어 명령을 받는다. M2까지는 권한 쪽(Standalone·리슨 서버 호스트)에서만 처리한다.
	 * M6에서 이 함수만 Server_SubmitUserCommand RPC로 바꾼다.
	 */
	void SubmitUserCommand(const FString& CommandText);

protected:
	virtual void BeginPlay() override;
};
