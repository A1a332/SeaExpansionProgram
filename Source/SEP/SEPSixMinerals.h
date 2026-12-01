// Copyright Monsue. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Resources/FGResourceDescriptor.h"
#include "SEPSixMinerals.generated.h"

/**
 * 六大矿物资源描述符（ 设计总览表，全部以设计表为准）：
 * 锌 T1 / 钛 T3 / 镁 T4 / 镭 T8 / 深钇 T10 / 星尘 T10。
 *
 * ── 为什么全部自建 ──────────────────────────────────────────────────────
 * 原版没有这六种物品 ⇒ 没有可复用的 UFGResourceDescriptor 资产；
 * 塞普通 UFGItemDescriptor 会被 `TSubclassOf<UFGResourceDescriptor>` 的
 * 运行期类型校验清成 nullptr（生物质/菌丝体踩过的同一个坑，见 SEPNodeResourceDescriptors.h）。
 * ⇒ 六个全部自建 `UFGResourceDescriptor` 子类，模式与生物质/菌丝体完全一致。
 *
 * ── 本轮范围（ 今天先把六大矿完成）───────────────────
 * 只做矿本身：物品类 + 资源表 + 里程碑 + 节点建造条目 + 节点外观。
 * 加工链配方 / MAM 研究 / 太空电梯交付项按设计表另有内容，晚点再做。
 *
 * ── 图标（占位方案）────────────────────────────────────────────────────
 * 六矿没有原版图标，先借"质感最接近的原版矿物"图标占位（设计表六矿外观页）：
 * 锌 -> 煤 （闪锌矿黑至红黑）
 * 钛 -> 铁矿石 （钛铁矿暗灰黑、金属光泽）
 * 镁 -> 石灰石 （菱镁矿奶白至浅黄）
 * 镭 -> 铀 （镭伴生于铀矿，深黑带绿）
 * 深钇 -> SAM （自创外星晶簇）
 * 星尘 -> 钦金 （碎晶面带亮点，像星空）
 * 正式图标/模型按设计表物品资产与建模页后续单独做，换图标只改 SEPApplyIcon 一处。
 *
 * ── 数值口径 ────────────────────────────────────────────────────────────
 * 形态 RF_SOLID、堆叠 SS_MEDIUM（=100，与原矿石一致）、能量值 0（原矿石不可燃）。
 * mRadioactiveDecay = 0：设计表未写镭带辐射，先不为；要加时只改镭这一个构造函数。
 */

UCLASS()
class USEPSepZincResource : public UFGResourceDescriptor
{
    GENERATED_BODY()

public:
    USEPSepZincResource();

    /** 借原版煤的图标（占位，见文件头注释）。 */
    static void SEPApplyIcon();

protected:
    virtual UTexture2D* Internal_GetSmallIcon() const override;
};

UCLASS()
class USEPSepTitaniumResource : public UFGResourceDescriptor
{
    GENERATED_BODY()

public:
    USEPSepTitaniumResource();

    static void SEPApplyIcon();

protected:
    virtual UTexture2D* Internal_GetSmallIcon() const override;
};

UCLASS()
class USEPSepMagnesiumResource : public UFGResourceDescriptor
{
    GENERATED_BODY()

public:
    USEPSepMagnesiumResource();

    static void SEPApplyIcon();

protected:
    virtual UTexture2D* Internal_GetSmallIcon() const override;
};

UCLASS()
class USEPSepRadiumResource : public UFGResourceDescriptor
{
    GENERATED_BODY()

public:
    USEPSepRadiumResource();

    static void SEPApplyIcon();

protected:
    virtual UTexture2D* Internal_GetSmallIcon() const override;
};

UCLASS()
class USEPSepDeepYttriumResource : public UFGResourceDescriptor
{
    GENERATED_BODY()

public:
    USEPSepDeepYttriumResource();

    static void SEPApplyIcon();

protected:
    virtual UTexture2D* Internal_GetSmallIcon() const override;
};

UCLASS()
class USEPSepStardustResource : public UFGResourceDescriptor
{
    GENERATED_BODY()

public:
    USEPSepStardustResource();

    static void SEPApplyIcon();

protected:
    virtual UTexture2D* Internal_GetSmallIcon() const override;
};
