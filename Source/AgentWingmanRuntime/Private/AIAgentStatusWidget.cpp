#include "AIAgentStatusWidget.h"

#include "AIAgentStatusComponent.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Styling/CoreStyle.h"
#include "UI/IndicatorSystem/IndicatorDescriptor.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(AIAgentStatusWidget)

namespace AgentWingman::StatusWidgetPrivate
{
	UTextBlock* MakeText(UWidgetTree& Tree, const TCHAR* Name, float FontSize)
	{
		UTextBlock* Line = Tree.ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), Name);
		// 한글은 엔진 기본 글꼴의 대체 글꼴(DroidSansFallback)이 그린다.
		Line->SetFont(FCoreStyle::GetDefaultFontStyle("Bold", FontSize));
		Line->SetJustification(ETextJustify::Center);
		return Line;
	}

	void AddCentered(UVerticalBox& Box, UWidget* Widget)
	{
		if (UVerticalBoxSlot* LineSlot = Box.AddChildToVerticalBox(Widget))
		{
			LineSlot->SetHorizontalAlignment(HAlign_Center);
		}
	}

	FLinearColor GetSourceColor(EAIAgentSourceKind Kind)
	{
		switch (Kind)
		{
		case EAIAgentSourceKind::LLM: return FLinearColor(0.7f, 0.5f, 1.f);
		case EAIAgentSourceKind::Rule: return FLinearColor(0.35f, 1.f, 0.4f);
		case EAIAgentSourceKind::Recording: return FLinearColor(1.f, 0.85f, 0.25f);
		case EAIAgentSourceKind::GameAI: return FLinearColor(1.f, 0.3f, 0.5f);
		default: return FLinearColor(0.6f, 0.6f, 0.6f);
		}
	}

	FLinearColor GetToneColor(AgentWingman::Status::ETone Tone)
	{
		switch (Tone)
		{
		case AgentWingman::Status::ETone::Busy: return FLinearColor(0.3f, 0.9f, 1.f);
		case AgentWingman::Status::ETone::Problem: return FLinearColor(1.f, 0.45f, 0.1f);
		case AgentWingman::Status::ETone::Normal:
		default: return FLinearColor(0.85f, 0.85f, 0.85f);
		}
	}
}

TSharedRef<SWidget> UAIAgentStatusWidget::RebuildWidget()
{
	using namespace AgentWingman::StatusWidgetPrivate;

	if (WidgetTree && !WidgetTree->RootWidget)
	{
		UBorder* Background = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("Background"));
		Background->SetBrushColor(FLinearColor(0.f, 0.f, 0.f, 0.55f));
		Background->SetPadding(FMargin(10.f, 4.f));
		UVerticalBox* Box = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(), TEXT("Lines"));
		Background->SetContent(Box);
		UHorizontalBox* FirstLine = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass(), TEXT("FirstLine"));
		SourceLine = MakeText(*WidgetTree, TEXT("SourceLine"), 14.f);
		CommandLine = MakeText(*WidgetTree, TEXT("CommandLine"), 14.f);
		StateLine = MakeText(*WidgetTree, TEXT("StateLine"), 17.f);
		if (UHorizontalBoxSlot* SourceSlot = FirstLine->AddChildToHorizontalBox(SourceLine))
		{
			SourceSlot->SetPadding(FMargin(3.f, 0.f));
		}
		FirstLine->AddChildToHorizontalBox(CommandLine);
		AddCentered(*Box, FirstLine);
		AddCentered(*Box, StateLine);
		WidgetTree->RootWidget = Background;
		SetVisibility(ESlateVisibility::HitTestInvisible);
	}
	Refresh();
	return Super::RebuildWidget();
}

void UAIAgentStatusWidget::BindIndicator_Implementation(UIndicatorDescriptor* Indicator)
{
	Unbind();
	StatusComponent = Indicator ? Cast<UAIAgentStatusComponent>(Indicator->GetDataObject()) : nullptr;
	if (UAIAgentStatusComponent* Component = StatusComponent.Get())
	{
		DisplayChangedHandle = Component->OnDisplayChanged.AddUObject(this, &ThisClass::Refresh);
	}
	Refresh();
}

void UAIAgentStatusWidget::UnbindIndicator_Implementation(const UIndicatorDescriptor* Indicator)
{
	Unbind();
}

void UAIAgentStatusWidget::Unbind()
{
	if (UAIAgentStatusComponent* Component = StatusComponent.Get())
	{
		Component->OnDisplayChanged.Remove(DisplayChangedHandle);
	}
	DisplayChangedHandle.Reset();
	StatusComponent.Reset();
}

void UAIAgentStatusWidget::Refresh()
{
	const UAIAgentStatusComponent* Component = StatusComponent.Get();
	if (!Component || !SourceLine || !CommandLine || !StateLine)
	{
		return;
	}

	const AgentWingman::Status::FDisplay& Display = Component->GetDisplay();
	SourceLine->SetText(FText::FromString(Display.Source));
	SourceLine->SetColorAndOpacity(FSlateColor(AgentWingman::StatusWidgetPrivate::GetSourceColor(Display.SourceKind)));
	SourceLine->SetVisibility(Display.Source.IsEmpty() ? ESlateVisibility::Collapsed : ESlateVisibility::HitTestInvisible);
	CommandLine->SetText(FText::FromString(FString::Printf(TEXT("\"%s\""), *Display.Command)));
	CommandLine->SetVisibility(Display.Command.IsEmpty() ? ESlateVisibility::Collapsed : ESlateVisibility::HitTestInvisible);
	StateLine->SetText(FText::FromString(Display.State));
	StateLine->SetColorAndOpacity(FSlateColor(AgentWingman::StatusWidgetPrivate::GetToneColor(Display.Tone)));
}
