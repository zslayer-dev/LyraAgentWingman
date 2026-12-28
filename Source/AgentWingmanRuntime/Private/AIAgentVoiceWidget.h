// 화면 아래 가운데의 두 줄. 윗줄은 내 음성(듣는 중, 인식 중, 들은 말, 실패 이유), 아랫줄은 동료의 말이다. 에셋 없이 C++로 만든다.

#pragma once

#include "Blueprint/UserWidget.h"
#include "AIAgentVoiceWidget.generated.h"

class UAIAgentVoiceComponent;
class UTextBlock;

UCLASS()
class UAIAgentVoiceWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	/** 화면에 올리고 이 컴포넌트의 글자를 따라간다. */
	void ShowFor(UAIAgentVoiceComponent* InVoice);

protected:
	virtual TSharedRef<SWidget> RebuildWidget() override;

private:
	void Refresh();

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> VoiceLine;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> WingmanLine;

	TWeakObjectPtr<UAIAgentVoiceComponent> Voice;
};
