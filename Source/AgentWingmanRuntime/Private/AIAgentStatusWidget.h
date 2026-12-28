// 동료 머리 위 상태 표시(M3.7). 에셋 없이 C++로 두 줄을 만든다: 출처(M3.6)와 받은 명령, 지금 상태.
// Lyra 인디케이터 캔버스가 만들고, 묶을 때 넘겨받은 UAIAgentStatusComponent의 값만 그린다.

#pragma once

#include "Blueprint/UserWidget.h"
#include "UI/IndicatorSystem/IActorIndicatorWidget.h"
#include "AIAgentStatusWidget.generated.h"

class UAIAgentStatusComponent;
class UTextBlock;

UCLASS()
class UAIAgentStatusWidget : public UUserWidget, public IIndicatorWidgetInterface
{
	GENERATED_BODY()

public:
	virtual void BindIndicator_Implementation(UIndicatorDescriptor* Indicator) override;
	virtual void UnbindIndicator_Implementation(const UIndicatorDescriptor* Indicator) override;

protected:
	virtual TSharedRef<SWidget> RebuildWidget() override;

private:
	void Unbind();
	void Refresh();

	/** 명령 앞의 출처. 명령과 색이 달라 글자 칸을 따로 둔다. */
	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> SourceLine;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> CommandLine;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> StateLine;

	TWeakObjectPtr<UAIAgentStatusComponent> StatusComponent;
	FDelegateHandle DisplayChangedHandle;
};
