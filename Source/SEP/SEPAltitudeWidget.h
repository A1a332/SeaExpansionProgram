#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "SEPAltitudeWidget.generated.h"

class UTextBlock;

/**
 * SEP 实时高度/深度显示控件（ ，方便测试海床 6000m）。
 *
 * 为什么自建 UMG 控件而不是 AddOnScreenDebugMessage：
 * `GEngine->AddOnScreenDebugMessage` 被 `#if !(UE_BUILD_SHIPPING || UE_BUILD_TEST)`
 * 包住（UnrealEngine.cpp:12028）—— Shipping（游戏实际运行版）里是空实现，
 * 玩家永远看不到。DrawDebugString 同样被 ENABLE_DRAW_DEBUG 裁剪。
 * UMG（UUserWidget + UTextBlock + AddToViewport）是正常游戏 UI 路径，Shipping 必显示。
 */
UCLASS()
class USEPSepAltitudeWidget : public UUserWidget
{
    GENERATED_BODY()

public:
    USEPSepAltitudeWidget(const FObjectInitializer& ObjectInitializer);

    /** NativeConstruct 里建 TextBlock（纯 C++ 控件，无蓝图资产）。 */
    virtual void NativeConstruct() override;

    /** NativeTick 每帧刷新高度文本。 */
    virtual void NativeTick(const FGeometry& MyGeometry, float InDeltaTime) override;

    /** 外部注入当前 Z（uu）。 */
    void SEPUpdateAltitude(double PawnZUU);

    /** 诊断通道：显示一行调试文本（第二行，黄色），用于定位
 * 便携矿机落点/交互命中问题（直接看屏幕，不用翻）。 */
    void SEPShowDiag(const FString& Text);

private:
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> AltText;

    /** 诊断行（第二行，黄色）：便携矿机落点/命中定位用。 */
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> DiagText;

    double LastZUU = 0.0;
    bool bTextReady = false;
};
