#include "AIAgentVoiceWidget.h"

#include "AIAgentVoiceComponent.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Layout/Anchors.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(AIAgentVoiceWidget)

namespace AgentWingman::VoiceWidgetPrivate
{
	/** 이보다 길면 줄을 바꾼다. */
	constexpr float WrapWidth = 860.f;

	const FLinearColor ProblemColor(1.f, 0.45f, 0.1f);

	void SetLine(UTextBlock& Line, const FString& Text, const FLinearColor& Color)
	{
		Line.SetText(FText::FromString(Text));
		Line.SetColorAndOpacity(FSlateColor(Color));
		Line.SetVisibility(Text.IsEmpty() ? ESlateVisibility::Collapsed : ESlateVisibility::HitTestInvisible);
	}
}

void UAIAgentVoiceWidget::ShowFor(UAIAgentVoiceComponent* InVoice)
{
	Voice = InVoice;
	if (InVoice)
	{
		InVoice->OnChanged.AddUObject(this, &ThisClass::Refresh);
	}
	AddToViewport(50);
	// 아래 가운데. 체력·무기 표시와 겹치지 않게 조금 올린다.
	// SetPositionInViewport가 앵커를 왼쪽 위로 되돌리므로(GameViewportSubsystem.cpp의 SetWidgetSlotPosition) 위치를 먼저 정한다.
	SetPositionInViewport(FVector2D(0.0, -170.0), false);
	SetAnchorsInViewport(FAnchors(0.5f, 1.f));
	SetAlignmentInViewport(FVector2D(0.5, 1.0));
	Refresh();
}

TSharedRef<SWidget> UAIAgentVoiceWidget::RebuildWidget()
{
	if (WidgetTree && !WidgetTree->RootWidget)
	{
		UBorder* Background = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("Background"));
		Background->SetBrushColor(FLinearColor(0.f, 0.f, 0.f, 0.6f));
		Background->SetPadding(FMargin(14.f, 6.f));
		UVerticalBox* Lines = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(), TEXT("Lines"));
		auto AddLine = [this, Lines](const TCHAR* Name)
		{
			UTextBlock* Line = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), Name);
			Line->SetFont(FCoreStyle::GetDefaultFontStyle("Bold", 18.f));
			Line->SetJustification(ETextJustify::Center);
			Line->SetWrapTextAt(AgentWingman::VoiceWidgetPrivate::WrapWidth);
			Lines->AddChildToVerticalBox(Line);
			return Line;
		};
		VoiceLine = AddLine(TEXT("VoiceLine"));
		WingmanLine = AddLine(TEXT("WingmanLine"));
		Background->SetContent(Lines);
		WidgetTree->RootWidget = Background;
	}
	Refresh();
	return Super::RebuildWidget();
}

void UAIAgentVoiceWidget::Refresh()
{
	using namespace AgentWingman::VoiceWidgetPrivate;

	const UAIAgentVoiceComponent* Component = Voice.Get();
	if (!Component || !VoiceLine || !WingmanLine)
	{
		return;
	}
	const FString& MyText = Component->GetDisplayText();
	const FString& WingmanText = Component->GetWingmanText();
	SetLine(*VoiceLine, MyText, Component->IsDisplayProblem() ? ProblemColor
		: Component->GetState() == EAIAgentVoiceState::Idle ? FLinearColor::White : FLinearColor(0.3f, 0.9f, 1.f));
	// 초록은 동료의 몸 색과 같은 계열이다.
	SetLine(*WingmanLine, WingmanText.IsEmpty() ? FString() : TEXT("동료: ") + WingmanText, Component->IsWingmanProblem() ? ProblemColor : FLinearColor(0.45f, 1.f, 0.55f));
	SetVisibility(MyText.IsEmpty() && WingmanText.IsEmpty() ? ESlateVisibility::Collapsed : ESlateVisibility::HitTestInvisible);
}
