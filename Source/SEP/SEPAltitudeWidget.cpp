#include "SEPAltitudeWidget.h"

#include "Components/TextBlock.h"          // UTextBlock
#include "Components/CanvasPanel.h"        // UCanvasPanel
#include "Components/CanvasPanelSlot.h"    // UCanvasPanelSlot
#include "Blueprint/WidgetTree.h"          // WidgetTree->ConstructWidget
#include "Engine/World.h"                  // ★时钟：GetWorld()->GetTimeSeconds()

USEPSepAltitudeWidget::USEPSepAltitudeWidget(const FObjectInitializer& ObjectInitializer)
    : Super(ObjectInitializer)
{
}

void USEPSepAltitudeWidget::NativeConstruct()
{
    Super::NativeConstruct();

    // ★2026-11-24 纯 C++ UUserWidget 默认可能不 tick：这里强制走 UpdateCanTick()
    //   注册 NativeTick（UUserWidget::UpdateCanTick 里 !WidgetBPClass => bCanTick=true）。
    UpdateCanTick();

    // 纯 C++ 控件：CanvasPanel 根 + TextBlock 子项，定位左上角（无蓝图资产）。
    if (WidgetTree)
    {
        UCanvasPanel* Root = WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass(), TEXT("SEP_AltRoot"));
        if (!Root)
        {
            return;
        }
        WidgetTree->RootWidget = Root;

        AltText = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("SEP_AltText"));
        if (AltText)
        {
            // ★2026-11-24 改成亮红大字：，加大/加亮确保可见可诊断
            AltText->SetText(FText::FromString(TEXT("SEP 高度: --")));
            AltText->SetColorAndOpacity(FSlateColor(FLinearColor(1.f, 0.15f, 0.15f, 1.f)));  // 亮红
            AltText->SetFont(FCoreStyle::GetDefaultFontStyle("Bold", 24));
            AltText->SetShadowColorAndOpacity(FLinearColor(0.f, 0.f, 0.f, 1.f));  // 黑阴影，亮背景下可读
            AltText->SetShadowOffset(FVector2D(3.f, 3.f));

            UCanvasPanelSlot* AltSlot = Root->AddChildToCanvas(AltText);
            if (AltSlot)
            {
                // 左上角固定：anchors 左上 + 小偏移
                AltSlot->SetAnchors(FAnchors(0.f, 0.f, 0.f, 0.f));
                AltSlot->SetPosition(FVector2D(20.f, 20.f));
                AltSlot->SetAutoSize(true);
            }
            bTextReady = true;
        }

        // 诊断行（第二行，黄色）：便携矿机落点/命中定位用。
        DiagText = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("SEP_DiagText"));
        if (DiagText)
        {
            DiagText->SetText(FText::FromString(TEXT("SEP diag: --")));
            DiagText->SetColorAndOpacity(FSlateColor(FLinearColor(1.f, 1.f, 0.f, 1.f)));  // 黄色
            DiagText->SetFont(FCoreStyle::GetDefaultFontStyle("Bold", 16));
            DiagText->SetShadowColorAndOpacity(FLinearColor(0.f, 0.f, 0.f, 1.f));
            DiagText->SetShadowOffset(FVector2D(2.f, 2.f));

            UCanvasPanelSlot* DiagSlot = Root->AddChildToCanvas(DiagText);
            if (DiagSlot)
            {
                DiagSlot->SetAnchors(FAnchors(0.f, 0.f, 0.f, 0.f));
                DiagSlot->SetPosition(FVector2D(20.f, 48.f));   // 高度行下方
                DiagSlot->SetAutoSize(true);
            }
        }
    }
}

void USEPSepAltitudeWidget::SEPShowDiag(const FString& Text)
{
    if (bTextReady && DiagText)
    {
        DiagText->SetText(FText::FromString(Text));
    }
}

void USEPSepAltitudeWidget::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
    Super::NativeTick(MyGeometry, InDeltaTime);

    if (bTextReady && AltText)
    {
        const float ZM = static_cast<float>(LastZUU) / 100.f;   // 1m == 100uu
        FString Msg;
        if (ZM >= 0.f)
        {
            Msg = FString::Printf(TEXT("SEP 高度: +%.1f m (海拔)"), ZM);
        }
        else
        {
            Msg = FString::Printf(TEXT("SEP 深度: %.1f m (水下)"), -ZM);
        }
        // ★2026-11-24 游戏内时钟：昼夜6分钟一轮，从早上8点起步（同SEPEnvironment的Hours公式）。
        //   显示 hh:mm，让玩家知道当前游戏内时刻。
        if (UWorld* W = GetWorld())
        {
            const float Elapsed = W->GetTimeSeconds();
            const float Hours = FMath::Fmod(8.f + Elapsed / 360.f * 24.f, 24.f);
            const int32 HH = FMath::FloorToInt(Hours);
            const int32 MM = FMath::FloorToInt((Hours - HH) * 60.f);
            Msg += FString::Printf(TEXT("  |  游戏时间 %02d:%02d"), HH, MM);
        }
        AltText->SetText(FText::FromString(Msg));
    }
}

void USEPSepAltitudeWidget::SEPUpdateAltitude(double PawnZUU)
{
    LastZUU = PawnZUU;
}
