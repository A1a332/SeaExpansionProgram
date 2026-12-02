#include "SEPNodeHologram.h"

#include "Buildables/FGBuildable.h"
#include "Buildables/FGBuildableFoundation.h"   // AFGBuildableFoundation（只准建在地基上）
#include "Buildables/FGBuildableRamp.h"         // AFGBuildableRamp（斜坡也是 foundation 子类）
#include "Components/ActorComponent.h"
#include "Components/MeshComponent.h"           // UMeshComponent（SetupComponent 里要判类型）
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Materials/MaterialInstanceDynamic.h"   // ★12-02 12:4x 运行时调 HoloTiling（零 cook）
#include "GameFramework/Character.h"                    // ACharacter（取玩家脚下真实地面）
#include "GameFramework/CharacterMovementComponent.h"   // UCharacterMovementComponent::CurrentFloor
#include "GameFramework/PlayerController.h"             // APlayerController::GetPawn()
#include "EngineUtils.h"                        // TActorIterator（找世界里的全息图实例）
#include "Kismet/GameplayStatics.h"             // GetAllActorsOfClass（节点计数：ABI 安全，替代 TActorIterator）
#include "FGRecipe.h"
#include "UObject/UObjectGlobals.h"
#include "Misc/FileHelper.h"                  // FFileHelper::LoadFileToString（节点倍率 txt）
#include "Misc/Paths.h"                       // FPaths::ProjectSavedDir

#include "SEPNodeBuildable.h"                   // AFGSEPNodeBuildable（打中自己节点的例外）
#include "SEPNodeBuildData.h"                   // USEPSepNodeRecipeBase
#include "SEPLocalize.h"                        // SEPSepLocalize（上限提示文案中英双语）
#include "FGSchematicManager.h"                 // ★11-30 18:3x AFGSchematicManager（节点上限按太空电梯阶段分段）
#include "FGSchematic.h"                        // UFGSchematic（反射读 mTechTier，不碰 SDK 布局）
#include "UObject/UnrealType.h"                 // FIntProperty / FTextProperty / FindFProperty
#include "SEPNodeVisuals.h"                     // 与 buildable 共用的外观解析
#include "Resources/FGResourceNodeManager.h"    // UFGResourceNodeData / FNodeMeshOverrides

// 识别轻量化（合并）地基所需（ 根因）
#include "AbstractInstanceManager.h"            // AAbstractInstanceManager::ResolveHit
#include "InstanceData.h"                       // FInstanceHandle
#include "FGLightweightBuildableSubsystem.h"    // ResolveLightweightInstance

DEFINE_LOG_CATEGORY_STATIC(LogSEPHologram, Log, All);

// --------------------------------------------------------------------------- //
// 氮气卫星布局：预览与实建共用同一份
// --------------------------------------------------------------------------- //
namespace
{
    struct FSEPNitroHoloLayout
    {
        TArray<FVector> Offsets;
        /** 记录时的全息图位置（用来确认建造的就是刚才预览的那一处）。 */
        FVector Anchor = FVector::ZeroVector;
        double Timestamp = 0.0;
    };

    /** 最近一次预览摆出的布局。 */
    FSEPNitroHoloLayout GSEPNitroHoloLayout;

    /** 有效期：玩家选完配方迟迟不放下时，别在很久以后还误用这份旧布局。 */
    constexpr double GSEPNitroHoloLayoutTTL = 20.0;

    /** 场地边缘到卫星外沿之间留的余量，避免贴着边线掉出去。 */
    constexpr float GSEPNitroEdgePadding = 20.f;

    /**
     * 上一次"重掷卫星布局"的时间（秒）。
     * 放置成功后预览要立刻换一组新布局（下一条消息），这里做 0.25s 节流，
     * 避免网格加载失败时每帧重建组件。
     */
    double GSEPNitroLastRerollTime = 0.0;
}

void SEPNitroField::ClampOffsetToField(FVector& InOutOffset, float SatelliteHalfSize)
{
    const float SafeHalf = FMath::Max(SatelliteHalfSize, 0.f);
    const float MaxOffset = FMath::Max(HalfSize - SafeHalf - GSEPNitroEdgePadding, 100.f);

    InOutOffset.X = FMath::Clamp(InOutOffset.X, -MaxOffset, MaxOffset);
    InOutOffset.Y = FMath::Clamp(InOutOffset.Y, -MaxOffset, MaxOffset);
}

void SEPNitroField::GenerateSatelliteOffsets(float SatelliteHalfSize, TArray<FVector>& OutOffsets)
{
    OutOffsets.Reset();

    const float SafeHalf = FMath::Max(SatelliteHalfSize, 0.f);
    // 两颗卫星外沿之间至少留 40uu 空隙（贴在一起看着就是一块石头）。
    const float MinCenterDist = SafeHalf * 2.f + 40.f;

    // ★11-29 **每次放置的卫星布局都要不一样**。
    // 原来按 90° 均分 + ±0.25rad 抖动 ⇒ 不管怎么随机，摆出来永远是"上下左右"四个方位，
    // 玩家一眼看过去就是"每次放置都一样"。现在改成纯随机角度 + 拒绝采样：
    // 角度全随机、半径随机，只约束"两两中心距 ≥ 卫星直径 + 余量"（不重叠），
    // 所以每次形状都不同，且不会叠成一堆。
    constexpr int32 MaxTriesPerSat = 400;
    for (int32 Index = 0; Index < SatelliteCount; ++Index)
    {
        FVector Chosen = FVector::ZeroVector;
        bool bPlaced = false;

        for (int32 Try = 0; Try < MaxTriesPerSat; ++Try)
        {
            const float Angle = FMath::FRandRange(0.f, 2.f * PI);
            const float Radius = FMath::FRandRange(SatelliteMinRadius, SatelliteMaxRadius);

            FVector Off(FMath::Cos(Angle) * Radius, FMath::Sin(Angle) * Radius, 0.f);
            // 夹进 7×7 会沿轴把点往里拉，所以距离校验必须放在夹紧**之后**。
            ClampOffsetToField(Off, SafeHalf);

            bool bTooClose = false;
            for (const FVector& Prev : OutOffsets)
            {
                if (FVector::Dist2D(Prev, Off) < MinCenterDist)
                {
                    bTooClose = true;
                    break;
                }
            }
            if (!bTooClose)
            {
                Chosen = Off;
                bPlaced = true;
                break;
            }
        }

        if (!bPlaced)
        {
            // 兜底（场地被夹得极端小、一直抽不到空位）：退回一根等分轴上，
            // 至少保证卫星数量不缺、也不会把数组长度搞乱。
            const float Angle = static_cast<float>(Index)
                * (2.f * PI / static_cast<float>(SatelliteCount));
            const float Radius = FMath::FRandRange(SatelliteMinRadius, SatelliteMaxRadius);
            Chosen = FVector(FMath::Cos(Angle) * Radius, FMath::Sin(Angle) * Radius, 0.f);
            ClampOffsetToField(Chosen, SafeHalf);
        }

        OutOffsets.Add(Chosen);
    }
}

bool SEPNitroField::ConsumeHoloLayout(const FVector& NearLocation, TArray<FVector>& OutOffsets)
{
    OutOffsets.Reset();

    if (GSEPNitroHoloLayout.Offsets.Num() != SEPNitroField::SatelliteCount)
    {
        return false;
    }
    if (FPlatformTime::Seconds() - GSEPNitroHoloLayout.Timestamp > GSEPNitroHoloLayoutTTL)
    {
        GSEPNitroHoloLayout.Offsets.Reset();
        return false;
    }
    // 位置对不上说明这不是刚才那一次放置（例如读档时所有节点重新 BeginPlay）。
    if (FVector::Dist2D(NearLocation, GSEPNitroHoloLayout.Anchor) > 600.f)
    {
        return false;
    }

    OutOffsets = GSEPNitroHoloLayout.Offsets;
    // 消费掉：下一次建造必须重新随机。
    GSEPNitroHoloLayout.Offsets.Reset();
    return true;
}

namespace
{
    /** 地基本身是否水平的阈值：Up·WorldUp 大于它就算水平（≈ 16°，挡住斜坡/歪放地基）。 */
    constexpr float GSEPFlatFoundationDot = 0.96f;

    /** 命中面是否水平的阈值：命中法线与向上方向（≈ 25°，挡住打在地基侧面）。 */
    constexpr float GSEPFlatHitNormalDot = 0.9f;

    /**
 * 把命中解析成命中的建筑类 + 该建筑的 Up 向量。
 *
 * 为什么需要（ ，全息图贴在海面上的根因）：
 * 大平台上连片相同的地基会被引擎合并进 `AFGLightweightBuildableSubsystem`
 * （不再有独立 actor 常驻世界）。此时命中结果里的 `GetActor()` 拿到的是
 * **子系统本身**，`IsA(AFGBuildableFoundation)` 永远为 false ⇒ 被判成
 * 不是地基⇒ `IsValidHitResult` 返回 false ⇒ 建造枪**不更新全息图位置**，
 * 于是全息图一直停在最后一次有效点（海面）。
 * 解法：命中不是 buildable 时，顺着实例句柄反查出真实的建筑类再判。
 */
    UClass* ResolveHitBuildableClass(const FHitResult& Hit, FVector& OutUp)
    {
        OutUp = FVector::UpVector;

        if (AActor* HitActor = Hit.GetActor())
        {
            if (HitActor->IsA(AFGBuildable::StaticClass()))
            {
                OutUp = HitActor->GetActorUpVector();
                return HitActor->GetClass();
            }
        }

        UObject* Ctx = Hit.GetComponent();
        if (!Ctx)
        {
            return nullptr;
        }

        AAbstractInstanceManager* Mgr = AAbstractInstanceManager::GetInstanceManager(Ctx);
        if (!Mgr || !AFGLightweightBuildableSubsystem::Get(Ctx))
        {
            return nullptr;
        }

        FInstanceHandle Handle;
        if (!Mgr->ResolveHit(Hit, Handle) || !Handle.IsInstanced())
        {
            return nullptr;
        }

        FLightweightBuildableInstanceRef Ref;
        if (!AFGLightweightBuildableSubsystem::ResolveLightweightInstance(Handle, Ref))
        {
            return nullptr;
        }

        OutUp = Ref.GetBuildableTransform().GetRotation().GetUpVector();
        return Ref.GetBuildableClass().Get();
    }

    /** 命中解析出来的类是不是平整地基。 */
    enum class ESePFloorVerdict : uint8
    {
        Ok,
        NotABuildable,      // 自然地面 / 水面 / 机器等
        NotAFoundation,
        Ramp,
        Tilted,
        NotFlatSurface,
    };

    ESePFloorVerdict JudgeFoundation(
        const FHitResult& Hit, UClass*& OutClass, FVector& OutUp)
    {
        OutUp = FVector::UpVector;
        OutClass = ResolveHitBuildableClass(Hit, OutUp);
        if (!OutClass)
        {
            return ESePFloorVerdict::NotABuildable;
        }
        if (!OutClass->IsChildOf(AFGBuildableFoundation::StaticClass()))
        {
            return ESePFloorVerdict::NotAFoundation;
        }
        if (OutClass->IsChildOf(AFGBuildableRamp::StaticClass()))
        {
            return ESePFloorVerdict::Ramp;
        }
        if (FVector::DotProduct(OutUp, FVector::UpVector) < GSEPFlatFoundationDot)
        {
            return ESePFloorVerdict::Tilted;
        }
        if (FMath::Abs(Hit.ImpactNormal.Z) < GSEPFlatHitNormalDot)
        {
            return ESePFloorVerdict::NotFlatSurface;
        }
        return ESePFloorVerdict::Ok;
    }
}

ASEPSepNodeHologram::ASEPSepNodeHologram()
{
    // 资源节点是平放的一坨，跟原版矿机一个性质：需要一个能站住的面。
    mNeedsValidFloor = true;
    mMaxPlacementFloorAngle = 90.f;
}

// --------------------------------------------------------------------------- //
// 节点类型上限（每一种节点最多可建造25个，超过25个后，给玩家提示）
// --------------------------------------------------------------------------- //
namespace
{
    /** 每种节点（按资源类型计，不区分纯度）的终局上限。 */
    constexpr int32 GSEPMaxNodesPerType = 25;

    /**
     * 测试期开关：**测试阶段关闭节点数量限制**（测试期别卡建造，
     * 方便反复放置/拆除验证），**正式发布前改回 true**。
     * 关闭时 SEPCheckNodeTypeLimit() 直接跳过，不做任何统计/拦截。
     *
     * ★11-30 18:3x ：正式打开。口径见 SEPNodeLimitForTier()。
     */
    constexpr bool GSEPNodeLimitEnabled = true;

    /**
     * ★★11-30 18:3x 单矿上限 25，但**挂太空电梯阶段分 4 段放开**
     *   。
     *
     *   Phase 1（HUB T0~T2）：5
     *   Phase 2（HUB T3~T4）：10
     *   Phase 3（HUB T5~T6）：20
     *   Phase 4（HUB T7~T8）：25（满）
     *
     * 判定口径：玩家**已购买的最高 HUB 里程碑档位**。
     * 取 mTechTier 走 UObject 反射而不是 UFGSchematic::GetTechTier()，
     * 原因见项目铁律：旧 SDK 与本体的成员偏移不一致时，直接读成员必取错值，
     * 反射是按名字查 FProperty，偏移由运行时自己算，天然对齐。
     */
    int32 SEPGetHighestTechTier(UWorld* World)
    {
        if (!World)
        {
            return 0;
        }
        AFGSchematicManager* Schematics = AFGSchematicManager::Get(World);
        if (!Schematics)
        {
            return 0;
        }

        TArray<TSubclassOf<UFGSchematic>> Purchased;
        Schematics->GetAllPurchasedSchematics(Purchased);

        int32 Best = 0;
        for (const TSubclassOf<UFGSchematic>& Schematic : Purchased)
        {
            if (!Schematic)
            {
                continue;
            }
            UObject* CDO = Schematic->GetDefaultObject();
            if (!CDO)
            {
                continue;
            }
            if (const FIntProperty* Prop =
                    FindFProperty<FIntProperty>(CDO->GetClass(), TEXT("mTechTier")))
            {
                Best = FMath::Max(Best, Prop->GetPropertyValue_InContainer(CDO));
            }
        }
        return FMath::Clamp(Best, 0, 8);
    }

    /**
     * ★12-01 23:5x 节点上限改按**资源类型固定额度**（作者推荐数量表），不分纯度。
     *   原来的"按 HUB 阶段 5/10/20/25 统一放开"作废 —— 每种矿有各自的终局数量，
     *   不再随阶段变化，也不再按纯度分档。额度全世界共用（联机 AlwaysRelevant）。
     *   表里没列的（旧档兼容的 Biomass 等）给保守默认 3。
     */
    int32 SEPNodeLimitForKey(FName Key, bool bMultiplayer)
    {
        struct FLimitEntry { const TCHAR* Key; int32 Limit; };
        static const FLimitEntry Limits[] = {
            { TEXT("Iron"),      6 },   // 铁矿 6
            { TEXT("Copper"),    4 },   // 铜矿 4
            { TEXT("Limestone"), 3 },   // 石灰石 3
            { TEXT("Leaves"),    2 },   // 草矿 2
            { TEXT("SAM"),       2 },   // SAM 2（12-02 用户调整：1→2）
            { TEXT("Quartz"),    3 },   // 石英 3（12-02 用户调整：4→3）
            { TEXT("Caterium"),  2 },   // 钕金 2（12-02 用户调整：3→2）
            { TEXT("Coal"),      4 },   // 煤矿 4
            { TEXT("Sulfur"),    2 },   // 硫矿 2（12-02 用户调整：4→2）
            { TEXT("Oil"),       4 },   // 原油 4
            { TEXT("Geyser"),    3 },   // 间歇泉 3（12-02 用户调整：6→3）
            { TEXT("Bauxite"),   2 },   // 铝土 2
            { TEXT("Uranium"),   1 },   // 铀矿 1
            { TEXT("Nitrogen"),  1 },   // 氮气 1
        };
        int32 Base = 3;   // 未列（Biomass 旧档兼容等）：保守默认
        for (const FLimitEntry& E : Limits)
        {
            if (Key == FName(E.Key)) { Base = E.Limit; break; }
        }

        // ★12-02 00:4x 节点数量倍率：同一个 cfg 里两套值，按 NetMode 自动选对应那行：
        //   <游戏安装目录>/FactoryGame/Configs/SEP_NodeMultiplier.cfg 内容（同 SML.cfg 一处）：
        //     SP=1        ← 单人模式（本机）
        //     MP=1        ← 服务器/多人联机（所有玩家须放同一份）
        //   单人(SP)上限 20、联机(MP)上限 10（防卡顿）；选图前改 cfg 重启生效；非法 = 默认 1。
        //   static 缓存各一套，读一次。
        static int32 MulSP = -1, MulMP = -1;
        int32& Mul = bMultiplayer ? MulMP : MulSP;
        if (Mul < 0)
        {
            Mul = 1;
            const FString CfgPath = FPaths::Combine(
                FPaths::ProjectDir(), TEXT("Configs"), TEXT("SEP_NodeMultiplier.cfg"));
            // ★12-02 01:1x cfg 由 SEPLoadCycleState 在载入存档时生成（新档/老档都覆盖）。
            //   这里只读，不生成；文件缺失时按默认 1 处理。
            TArray<FString> Lines;
            if (FFileHelper::LoadFileToStringArray(Lines, *CfgPath))
            {
                const TCHAR* Prefix = bMultiplayer ? TEXT("MP=") : TEXT("SP=");
                for (const FString& Line : Lines)
                {
                    const FString T = Line.TrimStartAndEnd();
                    if (!T.StartsWith(Prefix, ESearchCase::IgnoreCase)) { continue; }
                    // ★12-02 01:0x Atoi 只取小数点前的整数部分：1.5→1、2.9→2、0.5→0。
                    //   单人上限 20 / 联机上限 10（防卡顿）；越界回退默认 1。
                    const int32 Raw = FCString::Atoi(*T.Mid(3).TrimStartAndEnd());
                    const int32 HardMax = bMultiplayer ? 10 : 20;
                    if (Raw >= 1 && Raw <= HardMax) { Mul = Raw; }
                    break;
                }
            }
            UE_LOG(LogSEPHologram, Warning,
                TEXT("[SEPHologram] node multiplier (%s) from %s = %d"),
                bMultiplayer ? TEXT("MP") : TEXT("SP"), *CfgPath, Mul);
        }
        return Base * Mul;
    }

    /**
     * 把「当前/上限」写进 disqualifier CDO 的文案。
     * mDisqfualifyingText 是基类的 **protected** 成员，外部成员函数碰不到；
     * 又因为本机 UHT 跑不了（改 .h 类成员必 C2143），不能给子类加 setter
     * ⇒ 走反射 FTextProperty 写，零头文件改动、零 ABI 依赖。
     */
    void SEPSetNodeLimitText(int32 Count, int32 Limit)
    {
        // ★12-02 00:0x 拒绝文案固定：只在已达上限、拦第 N+1 个时显示。
        //   "比如铁矿 6/6，放第 7 个就提示【此节点数量已达上限】"。
        UObject* CDO = USEPSepNodeLimitDisqualifier::StaticClass()->GetDefaultObject();
        if (!CDO)
        {
            return;
        }
        FTextProperty* Prop = FindFProperty<FTextProperty>(CDO->GetClass(), TEXT("mDisqfualifyingText"));
        if (!Prop)
        {
            return;
        }
        // ★12-02 00:1x 旧档超量（Count > Limit）时多提示一句"请拆除多余节点"，
        //   正常放满（Count == Limit）只显示数量，避免误导玩家以为要拆刚放满的那些。
        const FString ZhText = (Count > Limit)
            ? FString::Printf(TEXT("此节点数量 %d/%d，超出上限，请拆除多余节点"), Count, Limit)
            : FString::Printf(TEXT("此节点数量 %d/%d"), Count, Limit);
        const FString EnText = (Count > Limit)
            ? FString::Printf(TEXT("Node count %d/%d - over limit, please remove extras"), Count, Limit)
            : FString::Printf(TEXT("Node count %d/%d"), Count, Limit);
        Prop->SetPropertyValue_InContainer(CDO, SEPSepLocalize(*ZhText, *EnText));
    }
}

USEPSepNodeLimitDisqualifier::USEPSepNodeLimitDisqualifier()
{
    // 原版建造枪显示的拒绝文案 = disqualifier CDO 的 mDisqfualifyingText
    //（FGConstructDisqualifier.h: GetDisqualifyingText(inClass) 读 CDO）。
    // ★11-30 18:3x 这里的数字只是兜底：真正显示时由 SEPSetNodeLimitText()
    //   每帧按「当前阶段上限」重写 CDO（阶段不同上限不同，5/10/20/25）。
    mDisqfualifyingText = SEPSepLocalize(
        TEXT("此节点数量已达上限"),
        TEXT("Node count limit reached"));
}

void ASEPSepNodeHologram::UpdateHologramPlacement(const FHitResult& hitResult)
{
    // Super 先跑：原版每帧会重置/维护 disqualifier 列表，随后再补挂我们的才不会被清掉。
    Super::UpdateHologramPlacement(hitResult);
    SEPCheckNodeTypeLimit();
}

void ASEPSepNodeHologram::SEPCheckNodeTypeLimit()
{
    // 测试期开关：关闭时不限制（见 GSEPNodeLimitEnabled 注释）。
    if (!GSEPNodeLimitEnabled)
    {
        return;
    }

    // 当前要建的节点类型 = 全息图当前配方的 SEPResourceKey（与 SEPApplyRecipeMesh 同源）。
    const TSubclassOf<UFGRecipe> Recipe = GetRecipe();
    const USEPSepNodeRecipeBase* RecipeCDO =
        Recipe ? Cast<USEPSepNodeRecipeBase>(Recipe->GetDefaultObject()) : nullptr;
    if (!Recipe || !RecipeCDO)
    {
        SEPNodeLimitDisqAdded = false;
        return;
    }
    const FName Key = RecipeCDO->SEPResourceKey;

    // 统计世界里该资源类型（不区分纯度）的 SEP 节点建造物。
    int32 Count = 0;
    // ★12-01 10:2x 实测限制不触发 ⇒ TActorIterator 在旧 SDK+520140 下走接口遍历
    //   会返回空（项目 ABI 铁律），改用 GetAllActorsOfClass（IsA 判定，不碰接口 vtable）。
    TArray<AActor*> AllNodes;
    UGameplayStatics::GetAllActorsOfClass(GetWorld(),
        AFGSEPNodeBuildable::StaticClass(), AllNodes);
    for (AActor* A : AllNodes)
    {
        const AFGSEPNodeBuildable* B = Cast<AFGSEPNodeBuildable>(A);
        if (IsValid(B) && B->SEPGetResourceKey() == Key)
        {
            ++Count;
        }
    }

    // ★12-01 23:5x 上限按资源类型固定（作者推荐数量表），不分纯度、不随阶段变。
    // ★12-02 00:2x 倍率按 NetMode 分本机/联机两套 txt。
    const bool bMultiplayerForLimit = GetWorld() && GetWorld()->GetNetMode() != NM_Standalone;
    const int32 Limit = SEPNodeLimitForKey(Key, bMultiplayerForLimit);

    // ★12-01 诊断：每 2 秒打一次计数，确认统计真的在跑（之前 TActorIterator 恒 0）。
    {
        static double LastNodeLimitDiag = -100.0;
        const double NowDiag = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
        if (NowDiag - LastNodeLimitDiag > 2.0)
        {
            LastNodeLimitDiag = NowDiag;
            UE_LOG(LogSEPHologram, Warning,
                TEXT("[SEPHologram] node limit check: key=%s count=%d limit=%d (total scanned=%d)"),
                *Key.ToString(), Count, Limit, AllNodes.Num());
        }
    }

    if (Count < Limit)
    {
        // 回到限内（玩家拆了节点等）：清掉 disqualifier 列表解除拦截。
        // 原版的净空/合法性检查每次放置更新都会重跑，被清掉的它会自己补回来。
        if (SEPNodeLimitDisqAdded)
        {
            SEPNodeLimitDisqAdded = false;
            ResetConstructDisqualifiers();
            UE_LOG(LogSEPHologram, Warning,
                TEXT("[SEPHologram] node limit released for '%s' (count=%d limit=%d)"),
                *Key.ToString(), Count, Limit);
        }
        return;
    }

    // 修第26个节点能放：原版每帧在 Super::UpdateHologramPlacement 里
    // **重建 disqualifier 列表**（先 Reset 再按净空/合法性重挂）。若我们用
    // `SEPNodeLimitDisqAdded` 布尔量挂过就不再挂，下一帧我们的 disqualifier
    // 已被 Super 清掉、但标志还是 true ⇒ 不再补挂 ⇒ 全息图变绿、第26个能放。
    // ⇒ 改为**每帧查列表实况**：列表里没有我们的 disqualifier 就补挂（AddUnique 语义），
    // 有就什么都不做。SEPNodeLimitDisqAdded 只作去重，不再决定是否挂。
    {
        // 先把「当前/上限」写进 CDO 文案（阶段不同上限不同，不能写死）。
        SEPSetNodeLimitText(Count, Limit);

        TArray<TSubclassOf<UFGConstructDisqualifier>> Existing;
        GetConstructDisqualifiers(Existing);
        if (!Existing.Contains(USEPSepNodeLimitDisqualifier::StaticClass()))
        {
            AddConstructDisqualifier(USEPSepNodeLimitDisqualifier::StaticClass());
            if (!SEPNodeLimitDisqAdded)
            {
                SEPNodeLimitDisqAdded = true;
                UE_LOG(LogSEPHologram, Warning,
                    TEXT("[SEPHologram] node type '%s' at limit (%d/%d) -> construction blocked with message"),
                    *Key.ToString(), Count, Limit);
            }
        }
    }
}

FString ASEPSepNodeHologram::SEPExplainInvalidHit(const FHitResult& hitResult) const
{
    UClass* HitClass = nullptr;
    FVector Up = FVector::UpVector;
    const ESePFloorVerdict Verdict = JudgeFoundation(hitResult, HitClass, Up);
    const FString ClassName = HitClass ? HitClass->GetName()
                                       : (hitResult.GetActor() ? hitResult.GetActor()->GetClass()->GetName()
                                                               : FString(TEXT("空")));
    switch (Verdict)
    {
    case ESePFloorVerdict::NotABuildable:  return TEXT("没打中建筑（自然地面/水面/空气）");
    case ESePFloorVerdict::NotAFoundation: return FString::Printf(TEXT("不是地基（打中了 %s）"), *ClassName);
    case ESePFloorVerdict::Ramp:           return FString::Printf(TEXT("斜坡不算平整地基（%s）"), *ClassName);
    case ESePFloorVerdict::Tilted:         return FString::Printf(TEXT("这块地基不是水平的（%s）"), *ClassName);
    case ESePFloorVerdict::NotFlatSurface: return FString::Printf(TEXT("命中面不是水平面（法线 Z=%.2f）"), hitResult.ImpactNormal.Z);
    default:                               return TEXT("可以建造");
    }
}

bool ASEPSepNodeHologram::IsValidHitResult(const FHitResult& hitResult) const
{
    AActor* HitActor = hitResult.GetActor();

    // 例外：打中的是我们已经放好的节点。
    // 节点自己带碰撞（矿机要用），如果这里判无效，建造枪就**不会更新位置**，
    // 结果就是新放的节点全堆在第一个位置。
    if (IsValid(HitActor) && HitActor->IsA(AFGSEPNodeBuildable::StaticClass()))
    {
        return Super::IsValidHitResult(hitResult);
    }

    // 例外 2：打中建造物背后那个原版真节点（tag 前缀 SEPNode:）。
    // 它只为便携矿机/矿机存在，同样不该挡住建造枪的放置射线。
    if (IsValid(HitActor))
    {
        for (const FName& Tag : HitActor->Tags)
        {
            if (Tag.ToString().StartsWith(TEXT("SEPNode:")))
            {
                return Super::IsValidHitResult(hitResult);
            }
        }
    }

    // ①~④ 全在 JudgeFoundation 里：类是否地基 / 是否斜坡 / 是否水平 / 命中面是否水平。
    // 兼容合并（轻量化）地基：平台上的连片地基没有独立 actor，
    // 命中拿到的是子系统，必须顺着实例句柄反查真实建筑类（详见 ResolveHitBuildableClass）。
    UClass* HitClass = nullptr;
    FVector Up = FVector::UpVector;
    const bool bOk = (JudgeFoundation(hitResult, HitClass, Up) == ESePFloorVerdict::Ok);

    // 只在判定结果变化时打一条，避免每帧刷屏。
    static FString GLastReject;
    if (!bOk)
    {
        const FString Reason = SEPExplainInvalidHit(hitResult);
        if (Reason != GLastReject)
        {
            GLastReject = Reason;
            UE_LOG(LogSEPHologram, Warning,
                TEXT("[SEPHologram] placement rejected: %s（资源节点只能建在平整地基上）"), *Reason);
        }
        return false;
    }
    GLastReject.Reset();

    return Super::IsValidHitResult(hitResult);
}

namespace
{
    // ★12-02 15:0x 肥鱼第2步诊断：原版 Hologram_Red_Inst 直贴标记
    static TWeakObjectPtr<UMaterialInterface> GSEPRawRedMat;

    // ★12-02 10:2x 缺材料红色：读原版 mPlacementMaterialState（UPROPERTY，含成本校验）。
    //   一手：FGHologram.h:283 注释 "SetPlacementMaterialState is updated when calling
    //   ValidatePlacementAndCost" ⇒ 缺材料时它是 HMS_ERROR(2)，且是持续字段不是一次性事件。
    //   GetHologramMaterialState() 只管落点合法性（不管钱），所以之前一直刷回青蓝。
    //   ABI 铁律：mPlacementMaterialState 是 FEnumProperty ⇒ 反射读底层 uint8，不碰 FORCEINLINE。
    static EHologramMaterialState SEPGetPlacementMaterialStateReflected(
        const ASEPSepNodeHologram* Holo)
    {
        if (!IsValid(Holo)) { return EHologramMaterialState::HMS_OK; }
        if (FEnumProperty* EP = FindFProperty<FEnumProperty>(
                Holo->GetClass(), TEXT("mPlacementMaterialState")))
        {
            const void* Ptr = EP->ContainerPtrToValuePtr<void>(Holo);
            if (const FNumericProperty* Num = EP->GetUnderlyingProperty())
            {
                const uint8 V = static_cast<uint8>(Num->GetUnsignedIntPropertyValue(Ptr));
                if (V <= static_cast<uint8>(EHologramMaterialState::HMS_ERROR))
                {
                    return static_cast<EHologramMaterialState>(V);
                }
            }
        }
        return EHologramMaterialState::HMS_OK;
    }
}

void ASEPSepNodeHologram::PostHologramPlacement(const FHitResult& hitResult, bool callForChildren)
{
    Super::PostHologramPlacement(hitResult, callForChildren);
    SEPApplyRecipeMesh();

    // ：需要修全息投影——不能只依赖原版 SetMaterialState
    // 来给我们的自建网格上材质（它只扫自己认识的组件）。这里每帧兜底刷一次，
    // 内部有材质没变就不设的短路，不会每帧重建渲染状态。
    // ★12-02 10:2x 每帧兜底刷材质读反射的 mPlacementMaterialState（含成本校验），
    //   缺材料时持续红色，不再被 GetHologramMaterialState() 刷回青蓝。
    SEPForceHoloMaterialOnOwnMesh(SEPGetPlacementMaterialStateReflected(this));

    // ：卫星布局的归属位置要跟着全息图走。
    // 玩家选完配方后还会拿着全息图走来走去，偏移列表本身不变（那才是预览看到的东西），
    // 但放置落点会变 —— 建造物 BeginPlay 时按最终落点校验，所以这里必须持续更新 Anchor，
    // 否则移动过之后放下会校验失败、退化成随机，造出来和预览不一样。
    if (GSEPNitroHoloLayout.Offsets.Num() == SEPNitroField::SatelliteCount)
    {
        GSEPNitroHoloLayout.Anchor = GetActorLocation();
        // 同时续期：玩家摆着不动超过 20s 再放下时，TTL 不能把这份布局判死
        // （判死 ⇒ buildable 另抽一组随机 ⇒ 造出来和预览不一样）。切走配方后本函数不再调用，
        // TTL 自然到期。
        GSEPNitroHoloLayout.Timestamp = FPlatformTime::Seconds();
    }
}

void ASEPSepNodeHologram::SetMaterialState(EHologramMaterialState state)
{
    Super::SetMaterialState(state);
    // ★12-02 10:2x 用反射读 mPlacementMaterialState（含缺材料成本校验），
    //   不用传进来的 state（它可能只是落点判定，缺材料时会被刷回 OK）。
    const EHologramMaterialState RealState = SEPGetPlacementMaterialStateReflected(this);
    // Super 可能把我们的自建网格也套上全息材质（它按组件扫），所以这里**强制**重刷一次，
    // 不能靠 SEPHoloLastInvalid 的短路 —— 否则同一状态连续调用时我们的网格会被 Super 染色。
    SEPHoloLastInvalid = -1;
    SEPForceHoloMaterialOnOwnMesh(RealState);
}

void ASEPSepNodeHologram::SEPForceHoloMaterialOnOwnMesh(EHologramMaterialState state)
{
    // 最终（：全息预览，和矿点实体对不对，的两者都一致）：
    //
    // 前几轮在实体样子和全息那种样子之间来回摆，是因为没把两件事拆开：
    // ① **网格本体的材质** —— 决定看起来是不是同一个东西；
    // ② **custom depth + stencil** —— 决定有没有原版那种全息高亮描边。
    // 两件事完全可以同时满足：
    // · 能建时：网格用**和实体同一份**资源原生材质（SEPHoloMaterials），
    // 观感 = 放下去以后的样子，一点都不差；
    // · 不能建时：换成 mInvalidPlacementMaterial（红/橙全息），一眼看出摆不了；
    // · 两种情况都常开 custom depth + 写 stencil ⇒ 全息高亮描边一直都在。
    // 为什么之前看着不像同一个东西：`mValidPlacementMaterial` 是半透明全息材质，
    // 背面的石片也一起透出来，轮廓还带发光，于是同一个网格在预览里显得又大又鼓，
    // 放下去（原生材质、不透明、有阴影）就显得又扁又小 —— 差别全在材质，不在几何。
    // （几何一致性已在里核对：全息 `meshRelLoc=V(Z=39.02) meshScale=0.70`，
    // 实体 `meshRelLoc=V(Z=39.02) meshScale=0.70`，同一个 `SEPFindNodeVisual`。）
    const bool bInvalid = (state != EHologramMaterialState::HMS_OK);

    UMaterialInterface* InvalidMat = Cast<UMaterialInterface>(mInvalidPlacementMaterial.Get());
    // ★12-02 14:3x 肥鱼诊断指令：别手动 NewObject 建 MID、别改任何参数。
    //   直接用原版 mInvalidPlacementMaterial（经 CreateDynamicMaterialInstance），
    //   网格形状已证明和 Robb 是同一份 ⇒ 若还粉，就 dump 参数逐项对比。
    //   ★同时打印两边材质路径，验证肥鱼的"压根不是一个材质"猜测。
    {
        static TWeakObjectPtr<UMaterialInstanceDynamic> CachedSEPHoloRedMID;
        static bool bTriedSEPHoloRed = false;
        if (!bTriedSEPHoloRed)
        {
            bTriedSEPHoloRed = true;
            UMaterialInterface* BaseMat = Cast<UMaterialInterface>(mInvalidPlacementMaterial.Get());
            UE_LOG(LogSEPHologram, Warning,
                TEXT("[SEPHoloRed] mInvalidPlacementMaterial=%s | path=%s"),
                BaseMat ? *BaseMat->GetName() : TEXT("NULL"),
                BaseMat ? *BaseMat->GetPathName() : TEXT("NULL"));

            // 清单 1：Hologram_Red_Inst（我一直在 LoadObject 的那个）
            if (UMaterialInterface* RedInst = LoadObject<UMaterialInterface>(nullptr,
                    TEXT("/Game/FactoryGame/Equipment/BuildGun/Material/Hologram_Red_Inst.Hologram_Red_Inst")))
            {
                UE_LOG(LogSEPHologram, Warning, TEXT("[SEPHoloRed] Hologram_Red_Inst=%s"), *RedInst->GetPathName());
                // dump 标量参数
                static const TCHAR* ScalarKeys[] = {
                    TEXT("HoloTiling"), TEXT("MaxOpacity"), TEXT("LineOpacity"),
                    TEXT("MinOpacity"), TEXT("LineOpacity"), TEXT("Darken"), TEXT("ColorShift") };
                for (const TCHAR* K : ScalarKeys)
                {
                    float V = -999.f;
                    if (RedInst->GetScalarParameterValue(FMaterialParameterInfo(K), V))
                    {
                        UE_LOG(LogSEPHologram, Warning, TEXT("[SEPHoloRed] RedInst scalar %s=%.3f"), K, V);
                    }
                }
                static const TCHAR* VecKeys[] = { TEXT("Color"), TEXT("ScanLineColor"), TEXT("EdgeGlowColor") };
                for (const TCHAR* K : VecKeys)
                {
                    FLinearColor V;
                    if (RedInst->GetVectorParameterValue(FMaterialParameterInfo(K), V))
                    {
                        UE_LOG(LogSEPHologram, Warning,
                            TEXT("[SEPHoloRed] RedInst vector %s=(%.3f,%.3f,%.3f)"),
                            K, V.R, V.G, V.B);
                    }
                }
            }

            // ★12-02 15:0x 肥鱼第1步：追 Parent 链，判 bodyMat 那个材质的真身。
            //   把 mInvalidPlacementMaterial 的父类一层层打出来，看是不是 Hologram_Red_Inst。
            if (BaseMat)
            {
                UMaterialInterface* Walk = BaseMat;
                for (int32 Depth = 0; Walk && Depth < 6; ++Depth)
                {
                    UE_LOG(LogSEPHologram, Warning,
                        TEXT("[SEPHoloRed] parentChain[%d]=%s"), Depth, *Walk->GetPathName());
                    UMaterialInterface* ParentMat = nullptr;
                    if (UMaterialInstance* Inst = Cast<UMaterialInstance>(Walk))
                    {
                        ParentMat = Inst->Parent.Get();
                    }
                    Walk = ParentMat;
                }
            }

            // ★12-02 15:0x 肥鱼第2步（一刀切开）：石堆两个槽直接 SetMaterial 原版材质，
            //   一个参数都不动。出来是 Robb 那种深红斜纹 ⇒ 问题在我们的 MID；
            //   还是粉 ⇒ 问题在渲染侧，跟参数无关。
            //   LoadObject 原版 Hologram_Red_Inst，不走 MID。
            UMaterialInterface* RawRedInst = LoadObject<UMaterialInterface>(nullptr,
                TEXT("/Game/FactoryGame/Equipment/BuildGun/Material/Hologram_Red_Inst.Hologram_Red_Inst"));
            CachedSEPHoloRedMID = nullptr;   // 不用 MID
            // 用一个额外 static 存"原版材质直贴"标记，下面 SetMaterial 时取
            GSEPRawRedMat = RawRedInst;
            UE_LOG(LogSEPHologram, Warning,
                TEXT("[SEPHoloRed] STEP2 raw Hologram_Red_Inst=%s (NO MID, NO param)"),
                RawRedInst ? TEXT("loaded") : TEXT("FAILED"));
        }
        // ★12-02 15:0x 肥鱼第2步：原版 Hologram_Red_Inst 直贴（零参数改动）
        if (UMaterialInterface* Raw = GSEPRawRedMat.Get())
        {
            InvalidMat = Raw;   // 一刀切开：直接用原版材质，不用 MID
        }
        else if (UMaterialInstanceDynamic* MID = CachedSEPHoloRedMID.Get())
        {
            InvalidMat = MID;
        }
    }
    UMaterialInterface* HoloFallback = Cast<UMaterialInterface>(mValidPlacementMaterial.Get());

    // 主节点网格 + 氮气的卫星预览网格都要刷（ ：
    // 建造氮气节点时只有一个节点，无其他节点）。
    TArray<UMeshComponent*> Targets;
    if (SEPHoloMesh && SEPHoloMesh->IsValidLowLevelFast())
    {
        Targets.Add(SEPHoloMesh);
    }
    for (const TObjectPtr<UStaticMeshComponent>& Sat : SEPHoloSatellites)
    {
        if (Sat && Sat->IsValidLowLevelFast())
        {
            Targets.Add(Sat);
        }
    }

    const uint8 Stencil = GetStencilForHologramMaterialState(state);

    // 诊断用：把每帧最终生效的材质 + stencil拼出来，变了才打一条。
    FString SlotDesc;
    for (UMeshComponent* Comp : Targets)
    {
        const int32 NumSlots = FMath::Max(Comp->GetNumMaterials(), 1);
        for (int32 Index = 0; Index < NumSlots; ++Index)
        {
            // 能建 ⇒ 用实体同一份原生材质（预览=放下去的样子）；
            // 不能建 ⇒ 用全息红材质当错误提示。都拿不到才退回另一种。
            UMaterialInterface* NativeMat = (Index < SEPHoloMaterials.Num())
                ? SEPHoloMaterials[Index].Get() : nullptr;

            UMaterialInterface* WantMat = bInvalid
                ? (InvalidMat ? InvalidMat : NativeMat)
                : (NativeMat ? NativeMat : HoloFallback);
            Comp->SetMaterial(Index, WantMat);

            if (Comp == SEPHoloMesh.Get())
            {
                SlotDesc += FString::Printf(TEXT(" [%d]%s"), Index,
                    WantMat ? *WantMat->GetName() : TEXT("<mesh default>"));
            }
        }
        // ★12-02 14:5x 肥鱼：白框=custom depth+stencil6 把石堆每个碎块单独描一圈
        //   （原版全息是整块网格所以只有外轮廓，石堆是碎块拼的才满身线框）。
        //   invalid 时关掉 custom depth 描边，valid 时保留原版蓝白全息描边。
        Comp->SetRenderCustomDepth(!bInvalid);
        Comp->SetCustomDepthStencilValue(Stencil);
    }

    // 诊断（状态/材质变化时才打）：stencil=5 是全息蓝白、6 是无效浅红、8 是拆除橙红（见 EOutlineColor）。
    const int8 Want = bInvalid ? 1 : 0;
    const bool bStateChanged = (SEPHoloLastInvalid != Want);
    if (bStateChanged || SlotDesc != SEPHoloLastSlotDesc)
    {
        SEPHoloLastInvalid = Want;
        SEPHoloLastSlotDesc = SlotDesc;

        FString BodyMat;
        if (bInvalid)
        {
            BodyMat = InvalidMat ? InvalidMat->GetName() : FString(TEXT("NULL"));
        }
        else if (SEPHoloMaterials.Num() > 0 && SEPHoloMaterials[0])
        {
            BodyMat = SEPHoloMaterials[0]->GetName();
        }
        else
        {
            BodyMat = TEXT("native/none->holo");
        }

        UE_LOG(LogSEPHologram, Warning,
            TEXT("[SEPHologram] own-mesh look state=%d invalid=%d customDepth=1 stencil=%d "
                 "bodyMat=%s mesh=%s targetCount=%d slots:%s"),
            (int32)state, bInvalid ? 1 : 0, (int32)Stencil, *BodyMat,
            (SEPHoloMesh && SEPHoloMesh->GetStaticMesh())
                ? *SEPHoloMesh->GetStaticMesh()->GetName() : TEXT("none"),
            Targets.Num(), *SlotDesc);
    }
}

// --------------------------------------------------------------------------- //
// 组件复制：不复制网格（修选配方即崩溃）
// --------------------------------------------------------------------------- //
USceneComponent* ASEPSepNodeHologram::SetupComponent(
    USceneComponent* attachParent,
    UActorComponent* componentTemplate,
    const FName& componentName,
    const FName& attachSocketName)
{
    // 崩溃根因（ ，栈在下面）：
    // AFGHologram::SetupComponent (FGHologram.cpp:852)
    // -> UFGHologramMaterialOverrideIdentifier::ApplyHologramMaterialOverrides
    // -> IInterface_AssetUserData::GetAssetUserData<>() ← EXCEPTION_ACCESS_VIOLATION
    // 原版会把 buildable 上的网格组件复制到全息图上，复制时对它做
    // 网格/组件上挂的材质覆盖数据类型查询。我们那个网格是**运行时按资源换的**，
    // 在这条路上是野指针，一问就炸。
    //
    // 解法：网格类组件一律不复制（原版注释明确写了 duplicator
    // 可以选择不复制某个组件，代价是它的子组件也不会被复制——这正是我们要的）。
    // 全息图的预览网格由本类自己新建（SEPEnsureHoloMesh），网格/缩放/偏移自己算，
    // 和 AFGSEPNodeBuildable 用的是同一张外观表，预览与实物永远一致。
    if (componentTemplate && componentTemplate->IsA(UMeshComponent::StaticClass()))
    {
        static bool GLoggedMeshSkip = false;
        if (!GLoggedMeshSkip)
        {
            GLoggedMeshSkip = true;
            UE_LOG(LogSEPHologram, Warning,
                TEXT("[SEPHologram] mesh component '%s' is NOT duplicated into the hologram "
                     "(preview mesh is created by the hologram itself)"),
                *componentTemplate->GetName());
        }
        return nullptr;
    }

    return Super::SetupComponent(attachParent, componentTemplate, componentName, attachSocketName);
}

UStaticMeshComponent* ASEPSepNodeHologram::SEPEnsureHoloMesh()
{
    if (SEPHoloMesh && SEPHoloMesh->IsValidLowLevelFast())
    {
        return SEPHoloMesh;
    }

    // 懒创建：**不能**放在构造函数里做子对象。
    // SetupComponents（复制阶段）在 BeginPlay 里跑，那时全息图上如果已经有网格组件，
    // 原版可能会对它做同样的材质覆盖查询 —— 干脆让复制阶段看到一个没有网格的全息图。
    USceneComponent* Root = GetRootComponent();
    SEPHoloMesh = NewObject<UStaticMeshComponent>(this, TEXT("SEPHoloMesh"));
    if (Root)
    {
        SEPHoloMesh->SetupAttachment(Root);
    }
    // 不参与 Nanite 流送（修 Nanite 流送崩溃，见 SEPNodeBuildable 里同一处注释）。
    // 在 RegisterComponent 之前设好，保证首个渲染状态就不带 Nanite 资源。
    SEPHoloMesh->bDisallowNanite = true;
    SEPHoloMesh->SetMobility(EComponentMobility::Movable);
    SEPHoloMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    SEPHoloMesh->RegisterComponent();
    SEPHoloMesh->SetVisibility(false);
    // 不设材质：全息图自己的合法/非法材质由 hologram 系统管，覆盖了就看不到能不能建。
    return SEPHoloMesh;
}

void ASEPSepNodeHologram::SEPApplyRecipeMesh()
{
    // 修全息投影显示成铁矿石节点：
    // 原来这里是一把一次性开关 —— 首次 PostHologramPlacement 时建造枪还没把配方塞进来，
    // `GetRecipe()` 为空就直接 return（不置位）；等配方到了外观又解析失败时**反手置了位**，
    // 于是这盏全息图永久停在 CDO 的默认网格（铁矿石）上，换配方也不刷新。
    // 现在改成记住上一次应用的资源 key：key 变了就重建，key 相同才跳过。
    const TSubclassOf<UFGRecipe> Recipe = GetRecipe();
    if (!Recipe)
    {
        return;   // 配方还没到，下一帧 PostHologramPlacement 再来
    }
    const USEPSepNodeRecipeBase* RecipeCDO = Cast<USEPSepNodeRecipeBase>(Recipe->GetDefaultObject());
    if (!RecipeCDO)
    {
        return;
    }

    if (RecipeCDO->SEPResourceKey == SEPAppliedKey)
    {
        // ★11-29 氮气**每次放置都要换一组卫星布局**，预览跟着换。
        // 建造时 buildable 会 ConsumeHoloLayout() 把这份布局取走并清空 ⇒
        // 这里看到"布局是空的"就说明上一份预览刚被放下去了，立刻重掷一组给下一次放置用。
        // 于是玩家拿着的预览永远等于接下来那一次的实际布局（看到什么就造出什么），
        // 而两次放置之间的形状是不同的。
        if (RecipeCDO->SEPResourceKey == FName(TEXT("Nitrogen"))
            && GSEPNitroHoloLayout.Offsets.Num() != SEPNitroField::SatelliteCount)
        {
            const double Now = FPlatformTime::Seconds();
            if (Now - GSEPNitroLastRerollTime > 0.25)
            {
                GSEPNitroLastRerollTime = Now;
                SEPBuildHoloSatellites(RecipeCDO->SEPResourceKey);
            }
        }

        // ：外观没变，但 actor 每帧在动（建造枪把它抬/降），
        // 所以要**每帧**重新把预览网格贴回地基（幂等，不会累积漂移）。
        SEPGroundHoloPreview();
        return;
    }

    // 与 AFGSEPNodeBuildable 共用同一份外观表（SEPNodeVisuals）：
    // 预览和实物必然一致；原版没有 NodeData 的资源（生物质/菌丝体/间歇泉）也能各自有样子。
    FSEPNodeVisual Visual;
    if (!SEPFindNodeVisual(RecipeCDO->SEPResourceKey, Visual) || !Visual.Mesh)
    {
        // （所有节点全息投影和实际放置都匹配不上）——
        // 这里是真凶：原来 `SEPAppliedKey = ...` 写在**解析之前**。
        // 首帧 NodeData 还没加载好 / 网格取不到时解析失败直接 return，
        // 但 key 已经等于目标资源了 ⇒ 下一帧走上面的早退，**永不重试**，
        // 这盏全息图就永久停在 CDO 的默认网格（铁矿石）上 —— 预览像铁矿石，放下去是目标矿。
        // 现在改成只有真的换上去之后才记 key，失败就每帧重试。
        UE_LOG(LogSEPHologram, Error,
            TEXT("[SEPHologram] no visual for resource '%s' -> will retry next frame"),
            *RecipeCDO->SEPResourceKey.ToString());
        return;
    }

    UStaticMeshComponent* Mesh = SEPEnsureHoloMesh();
    if (!Mesh)
    {
        return;   // 组件还没建好，下一帧重试（同样先别记 key）
    }

    Mesh->SetStaticMesh(Visual.Mesh);
    Mesh->SetRelativeScale3D(Visual.Scale3D());
    // ：记下外观表的原始偏移当贴地基准，之后每帧从它重算（幂等）。
    SEPHoloBaseOffset = Visual.Offset;
    Mesh->SetRelativeLocation(SEPHoloBaseOffset);
    Mesh->SetVisibility(true, /*bPropagateToChildren*/ true);

    // ：全息要和实体一致，而不是全息一个材质、放出来又是另一个材质
    // ⇒ 预览网格直接用**与实体同一份** Visual.Materials；能建时就是实体的样子。
    // （不能建时由 SEPForceHoloMaterialOnOwnMesh 临时换成红色全息材质当错误提示）
    SEPHoloMaterials.Reset();
    for (UMaterialInterface* Mat : Visual.Materials)
    {
        SEPHoloMaterials.Add(Mat);
    }
    for (int32 Index = 0; Index < Visual.Materials.Num(); ++Index)
    {
        if (Visual.Materials[Index])
        {
            Mesh->SetMaterial(Index, Visual.Materials[Index]);
        }
    }

    // 网格换了 ⇒ 材质状态需要重刷（否则上面的短路会让新网格保留纯色全息材质）。
    SEPHoloLastInvalid = -1;

    // 换成功之后才记账（见上面的说明）。
    SEPAppliedKey = RecipeCDO->SEPResourceKey;

    // 氮气是 1 主 + 4 卫星整体（数量见 SEPNitroField::SatelliteCount），预览把卫星也画出来。
    SEPBuildHoloSatellites(RecipeCDO->SEPResourceKey);

    // 网格刚换过 ⇒ 立刻补一次全息材质，否则第一帧会闪一下网格自带的实体材质。
    // ★12-02 10:2x 网格刚建好时用反射读 mPlacementMaterialState（含缺材料判定），
    //   缺材料期间新建的网格直接刷红，而不是刷成实体青蓝色。
    SEPForceHoloMaterialOnOwnMesh(SEPGetPlacementMaterialStateReflected(this));

    // ：网格/卫星都建好后，立刻按脚下地基贴一次地（之后每帧还会重贴）。
    SEPGroundHoloPreview();

    // 深夜：和 `[SEPNodeBuild] placed transform` 成对，专门定位预览与实物不一致。
    // 报同一组四个量（actor 绝对位置 / yaw / 网格相对位置 / 网格相对缩放），
    // 一对比就知道偏差出在 actor 落点、还是外观表、还是渲染层。
    UE_LOG(LogSEPHologram, Warning,
        TEXT("[SEPHologram] preview transform: actorLoc=%s yaw=%.1f meshRelLoc=%s meshScale=%s"),
        *GetActorLocation().ToCompactString(), GetActorRotation().Yaw,
        *Mesh->GetRelativeLocation().ToCompactString(), *Mesh->GetRelativeScale3D().ToCompactString());

    UE_LOG(LogSEPHologram, Warning,
        TEXT("[SEPHologram] preview '%s' <- %s (own mesh component, offset=%s, naniteAsset=%d, naniteComponent=off)"),
        *RecipeCDO->SEPResourceKey.ToString(), *Visual.Source,
        *Visual.Offset.ToCompactString(),
        Visual.Mesh->HasValidNaniteData() ? 1 : 0);
}

// --------------------------------------------------------------------------- //
// 修预览节点悬空：放置预览也要贴地（与 buildable 侧同套算法）
// --------------------------------------------------------------------------- //
float ASEPSepNodeHologram::SEPFindHoloGroundZ() const
{
    UWorld* World = GetWorld();
    const FVector ActorLoc = GetActorLocation();
    if (!World)
    {
        return ActorLoc.Z;
    }

    // 第三版（依旧悬空预览就是悬空的）：
    // **向下打射线**找脚下的真实承接面（地基 / 平台 / 海图底板），拿命中点 Z 当地面。
    // 为什么换掉扫 AFGBuildableFoundation：实证 `ground=450(actorZ)` /
    // `ground=597(actorZ)` —— 一块地基都没扫到，全部回退成 actor 自己的 Z，
    // 于是网格被贴到半空中的 actor 上，看起来永远悬空。
    // 射线是建造枪自己在用的判据（`JudgeFoundation` 也是打射线），不可能漏掉脚下那块；
    // 轻量化地基命中的是 AAbstractInstanceManager，命中点 Z 同样是真实顶面。
    {
        FCollisionQueryParams Params(FName(TEXT("SEPHoloGround")), /*bTraceComplex*/ true);
        Params.AddIgnoredActor(this);

        TArray<FHitResult> Hits;
        World->LineTraceMultiByChannel(
            Hits, ActorLoc + FVector(0.f, 0.f, 200.f), ActorLoc - FVector(0.f, 0.f, 6000.f),
            ECC_Visibility, Params);

        float FirstNodeZ     = -FLT_MAX;   // 重考：脚下第一个挡路资源节点的高度
        float BestFoundation = -FLT_MAX;   // 命中的地基/平台顶面（优先）
        float BestAny        = -FLT_MAX;   // 其他承接面（海图底板等，兜底）
        bool  bFoundation    = false;
        for (const FHitResult& H : Hits)
        {
            AActor* HitActor = H.GetActor();
            if (!HitActor || HitActor == this)
            {
                continue;
            }
            // 资源节点 / 我们自己的节点建造物**不是地面**（它们也是 AFGBuildable，
            // 以前正是被当成地面才把网格抬到人家头顶）。
            // ：节点那块岩石挂在独立的 `AFGNodeMeshActor` 上，也必须排除——
            // 否则射线打在它身上（ `ground=450`），预览又贴回半空。
            if (HitActor->IsA(AFGResourceNodeBase::StaticClass()) ||
                HitActor->IsA(AFGNodeMeshActor::StaticClass()) ||
                HitActor->IsA(AFGSEPNodeBuildable::StaticClass()))
            {
                // 重考：记下第一个挡路节点高度，下面从它下方再打射线绕过它。
                if (FirstNodeZ < -FLT_MAX + 1.f)
                {
                    FirstNodeZ = static_cast<float>(H.ImpactPoint.Z);
                }
                continue;
            }
            const float HitZ = static_cast<float>(H.ImpactPoint.Z);
            if (HitActor->IsA(AFGBuildableFoundation::StaticClass()))
            {
                if (HitZ > BestFoundation)
                {
                    BestFoundation = HitZ;
                    bFoundation = true;
                }
            }
            else if (HitZ > BestAny)
            {
                BestAny = HitZ;
            }
        }
        // 重考：射线被脚下浮空资源节点（BP_ResourceNode_C）挡住时，上面循环把节点
        // skip 后 BestFoundation/BestAny 都无效 ⇒ 会 fallback 到 actorZ 浮空。
        // 解法：从第一个节点 hit 的 Z 往下 10uu再打一条短射线（忽略节点），
        // 这次节点在射线起点之上、被忽略，射线能直接落到它脚下的平台（Z≈50）。
        if (BestFoundation <= -FLT_MAX && BestAny <= -FLT_MAX && FirstNodeZ > -FLT_MAX)
        {
            FCollisionQueryParams P2(FName(TEXT("SEPHoloGroundBelowNode")), /*bTraceComplex*/ true);
            P2.AddIgnoredActor(this);
            TArray<FHitResult> Hits2;
            const FVector StartBelow(ActorLoc.X, ActorLoc.Y, FirstNodeZ - 10.f);
            const FVector EndBelow  (ActorLoc.X, ActorLoc.Y, FirstNodeZ - 2000.f);
            World->LineTraceMultiByChannel(Hits2, StartBelow, EndBelow, ECC_Visibility, P2);
            for (const FHitResult& H : Hits2)
            {
                AActor* HitActor = H.GetActor();
                if (!HitActor || HitActor == this)
                {
                    continue;
                }
                if (HitActor->IsA(AFGResourceNodeBase::StaticClass()) ||
                    HitActor->IsA(AFGNodeMeshActor::StaticClass()) ||
                    HitActor->IsA(AFGSEPNodeBuildable::StaticClass()))
                {
                    continue;
                }
                const float HitZ = static_cast<float>(H.ImpactPoint.Z);
                if (HitZ > BestAny)
                {
                    BestAny = HitZ;
                }
            }
        }

        float GroundZ = ActorLoc.Z;
        const TCHAR* Src = TEXT("actorZ-fallback");
        if (bFoundation)
        {
            GroundZ = BestFoundation;
            Src = TEXT("trace-foundation");
        }
        else if (BestAny > -FLT_MAX)
        {
            GroundZ = BestAny;
            Src = TEXT("trace-surface");
        }
        // 重考：绝不用半空 actorZ 当兜底——那会让预览永久浮空。
        // 记下来的上次成功落到的地面才是可信兜底（和实体 buildable 同思路）。
        else if (SEPHoloMemGroundZ > -FLT_MAX)
        {
            GroundZ = SEPHoloMemGroundZ;
            Src = TEXT("lastGround");
        }

        // 重考：记住本次成功落到的地面，下次射线失效时仍可兜底（绝不用 actorZ）。
        // 注意：Src 是 const TCHAR*，不能拿它和字面量比地址（编译器 C4130）；
        // 改用明确的是否有任一可信地面源判断。
        const bool bLanded = bFoundation || (BestAny > -FLT_MAX) || (SEPHoloMemGroundZ > -FLT_MAX);
        if (bLanded)
        {
            SEPHoloMemGroundZ = GroundZ;
        }

        // 交叉校验（不再猜）：玩家脚下那块引擎判定站立面也是很硬的证据。
        // 射线偶尔会打到别的东西（岩石/探针/远处结构），但只要玩家就站在节点旁边（≤800uu），
        // 他脚下的平台面就是要贴的那块地基。两者差 >20uu 时以玩家脚下为准。
        float PawnFloorZ = 0.f;
        bool  bPawnFloorValid = false;
        FString PawnFloorSrc = TEXT("none");
        if (APlayerController* PC = World->GetFirstPlayerController())
        {
            if (ACharacter* Character = Cast<ACharacter>(PC->GetPawn()))
            {
                if (UCharacterMovementComponent* Move = Character->GetCharacterMovement())
                {
                    const FHitResult& FloorHit = Move->CurrentFloor.HitResult;
                    const AActor* FloorActor = FloorHit.GetActor();
                    PawnFloorSrc = FloorActor ? FloorActor->GetClass()->GetName() : TEXT("?");
                    const float FloorZ = static_cast<float>(FloorHit.ImpactPoint.Z);
                    const float Dist2D = static_cast<float>(FVector::Dist2D(Character->GetActorLocation(), ActorLoc));
                    // 只有脚下确实是地基/平台才信：避免玩家站到岩石顶上反而把节点顶高。
                    if (Move->IsMovingOnGround() && Dist2D <= 800.f &&
                        FMath::Abs(FloorZ - ActorLoc.Z) <= 400.f && FloorActor &&
                        FloorActor->IsA(AFGBuildableFoundation::StaticClass()))
                    {
                        PawnFloorZ = FloorZ;
                        bPawnFloorValid = true;
                    }
                }
            }
        }
        if (bPawnFloorValid && FMath::Abs(PawnFloorZ - GroundZ) > 20.f)
        {
            GroundZ = PawnFloorZ;
            Src = TEXT("pawnFloor");
        }

        // 每帧调用 ⇒ 只在地面值有实质变化时打，避免刷屏。
        if (FMath::Abs(GroundZ - SEPHoloLastGroundZ) > 25.f)
        {
            SEPHoloLastGroundZ = GroundZ;
            UE_LOG(LogSEPHologram, Warning,
                TEXT("[SEPHologram] ground=%.0f (%s) actorZ=%.0f"), GroundZ, Src, ActorLoc.Z);
        }

        // 诊断（还是悬空，不再猜）：把玩家脚下真实地面和
        // 射线上到底打到了谁一起打出来，1 秒一次。
        const double Now = World->GetTimeSeconds();
        if (Now - SEPHoloLastDiagTime > 1.0)
        {
            SEPHoloLastDiagTime = Now;
            UE_LOG(LogSEPHologram, Warning,
                TEXT("[SEPHologram] diag XY=(%.0f,%.0f) actorZ=%.1f ground=%.1f(%s) pawnFloor=%.1f(%s) hits=%d"),
                ActorLoc.X, ActorLoc.Y, ActorLoc.Z, GroundZ, Src, PawnFloorZ, *PawnFloorSrc, Hits.Num());
            for (int32 Index = 0; Index < FMath::Min(Hits.Num(), 12); ++Index)
            {
                const FHitResult& H = Hits[Index];
                const AActor* HitActor = H.GetActor();
                UE_LOG(LogSEPHologram, Warning,
                    TEXT("[SEPHologram]   hit[%d] Z=%.1f dist=%.1f actor=%s class=%s"),
                    Index, static_cast<float>(H.ImpactPoint.Z),
                    (ActorLoc.Z + 200.f) - static_cast<float>(H.ImpactPoint.Z),
                    HitActor ? *HitActor->GetName() : TEXT("null"),
                    HitActor ? *HitActor->GetClass()->GetName() : TEXT("null"));
            }
        }
        return GroundZ;
    }
}

// 贴地基准：网格下方埋地突出排除出贴地基准，盒底 / 贴地基准都夹到 actor 原点（0），
// 与 buildable 同口径 ⇒ 全息预览 actor 直接坐到地面、埋地那截沉进平台被遮住。
void ASEPSepNodeHologram::SEPGroundHoloMesh(UStaticMeshComponent* Mesh, const FVector& BaseOffset, float GroundZ)
{
    if (!Mesh || !Mesh->GetStaticMesh())
    {
        return;
    }
    const FVector ActorLoc = GetActorLocation();

    // 把网格 8 个角点按基准偏移 + 当前缩放投到 actor 空间，取 AABB 最低点（模型最低点相对 actor）。
    // 每次从 BaseOffset 重算（幂等）：即使每帧调用也不会把上一帧的位移重复累加。
    // 与 buildable `SEPUpdateCollision` 同一套几何，绝不偏。
    const FBoxSphereBounds Raw = Mesh->GetStaticMesh()->GetBounds();
    const FTransform RelTM(FRotator::ZeroRotator, BaseOffset, Mesh->GetRelativeScale3D());
    FVector Corners[8];
    int32 CornerIdx = 0;
    for (int32 sx = -1; sx <= 1; sx += 2)
    {
        for (int32 sy = -1; sy <= 1; sy += 2)
        {
            for (int32 sz = -1; sz <= 1; sz += 2)
            {
                const FVector Corner = Raw.Origin + FVector(
                    Raw.BoxExtent.X * static_cast<float>(sx),
                    Raw.BoxExtent.Y * static_cast<float>(sy),
                    Raw.BoxExtent.Z * static_cast<float>(sz));
                Corners[CornerIdx++] = RelTM.TransformPosition(Corner);
            }
        }
    }
    const FBox LocalBox(Corners, 8);
    // 晚（与 buildable 同口径）：贴地基准 = 模型最低点 + 底部突出尖的抬高量
    // ⇒ 对齐的是**石板主体底面**，预览里石板底面平贴平台顶面，那截尖沉进平台。
    const float TargetZ = GroundZ;
    const float HoloRaise = SEPNodeContactRaise(LocalBox.Min.Z, LocalBox.Max.Z, SEPAppliedKey);
    const float GroundContactZ = LocalBox.Min.Z + HoloRaise;
    const float HologramBottomWorld = ActorLoc.Z + GroundContactZ;
    const float Delta = HologramBottomWorld - TargetZ;
    // 从基准平移出一个新 Z（-Delta 使最低点落在 TargetZ）。
    Mesh->SetRelativeLocation(FVector(BaseOffset.X, BaseOffset.Y, BaseOffset.Z - Delta));

    // 每帧调用：只有地面或位移有实质变化时才打，避免刷屏。
    if (FMath::Abs(Delta - SEPHoloLastLogDelta) > 25.f)
    {
        SEPHoloLastLogDelta = Delta;
        UE_LOG(LogSEPHologram, Warning,
            TEXT("[SEPHologram] grounded preview mesh: bottom %.0f -> %.0f (shift %.0f) ground=%.0f raise=%.0f"),
            HologramBottomWorld, TargetZ, Delta, GroundZ, HoloRaise);
    }
}

void ASEPSepNodeHologram::SEPGroundHoloPreview()
{
    const float GroundZ = SEPFindHoloGroundZ();
    // 重考（全息预览 actor 停在半空 101~127）：建造枪把全息 actor 放在
    // 瞄准点上方，但节点预览应当**坐在地面**才和最终放置的实体一致。每帧把 actor 本体也拉到 GroundZ
    // （保留 XY），否则 actor 悬在半空、只有子网格被相对偏移压下来，摆的时候看着就是幽灵浮空。
    {
        const FVector HL = GetActorLocation();
        if (FMath::Abs(HL.Z - GroundZ) > 1.f)
        {
            SetActorLocation(FVector(HL.X, HL.Y, GroundZ));
        }
    }

    if (SEPHoloMesh && SEPHoloMesh->IsValidLowLevelFast() && SEPHoloMesh->GetStaticMesh())
    {
        SEPGroundHoloMesh(SEPHoloMesh, SEPHoloBaseOffset, GroundZ);
    }

    const int32 Count = FMath::Min(SEPHoloSatellites.Num(), SEPHoloSatBaseOffsets.Num());
    for (int32 Index = 0; Index < Count; ++Index)
    {
        UStaticMeshComponent* Sat = SEPHoloSatellites[Index];
        if (Sat && Sat->IsValidLowLevelFast() && Sat->GetStaticMesh())
        {
            SEPGroundHoloMesh(Sat, SEPHoloSatBaseOffsets[Index], GroundZ);
        }
    }
}

// --------------------------------------------------------------------------- //
// 氮气预览：卫星的幽灵网格（数量见 SEPNitroField::SatelliteCount）
// --------------------------------------------------------------------------- //
void ASEPSepNodeHologram::SEPBuildHoloSatellites(FName ResourceKey)
{
    for (const TObjectPtr<UStaticMeshComponent>& Old : SEPHoloSatellites)
    {
        if (Old && Old->IsValidLowLevelFast())
        {
            Old->DestroyComponent();
        }
    }
    SEPHoloSatellites.Reset();
    SEPHoloSatBaseOffsets.Reset();

    if (ResourceKey != FName(TEXT("Nitrogen")))
    {
        return;
    }

    UStaticMesh* SatMesh = LoadObject<UStaticMesh>(nullptr,
        TEXT("/Game/FactoryGame/Resource/RawResources/FrackingNode/SM_FrackingNode_Small_01.SM_FrackingNode_Small_01"));
    if (!SatMesh)
    {
        UE_LOG(LogSEPHologram, Error, TEXT("[SEPHologram] nitrogen satellite mesh missing"));
        return;
    }

    USceneComponent* Root = GetRootComponent();
    // ：全息投影也是随机的，放置出来的要和全息投影一致。
    // ⇒ 预览和实建调**同一个**生成器（SEPNitroField::GenerateSatelliteOffsets），
    // 并且把这组偏移记进 GSEPNitroHoloLayout，建造时由 buildable 取走。
    const FBoxSphereBounds SB = SatMesh->GetBounds();
    const float SatHalfSize = FMath::Max(SB.BoxExtent.X, SB.BoxExtent.Y);

    TArray<FVector> Offsets;
    SEPNitroField::GenerateSatelliteOffsets(SatHalfSize, Offsets);

    for (int32 Index = 0; Index < Offsets.Num(); ++Index)
    {
        UStaticMeshComponent* Comp = NewObject<UStaticMeshComponent>(
            this, *FString::Printf(TEXT("SEPHoloSatellite%d"), Index));
        if (Root)
        {
            Comp->SetupAttachment(Root);
        }
        Comp->bDisallowNanite = true;
        Comp->SetMobility(EComponentMobility::Movable);
        Comp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Comp->RegisterComponent();
        Comp->SetStaticMesh(SatMesh);
        Comp->SetRelativeLocation(Offsets[Index]);
        Comp->SetVisibility(true, /*bPropagateToChildren*/ true);
        // ：记下卫星的贴地基准，实际接地交给每帧的 SEPGroundHoloPreview()。
        SEPHoloSatBaseOffsets.Add(Offsets[Index]);
        SEPHoloSatellites.Add(Comp);
    }

    // 记下这次预览的布局，等玩家真的放下时给 buildable 用。
    GSEPNitroHoloLayout.Offsets = Offsets;
    GSEPNitroHoloLayout.Anchor = GetActorLocation();
    GSEPNitroHoloLayout.Timestamp = FPlatformTime::Seconds();

    // 打印实际布局（卫星数量可配置，别再写死 4 组）
    FString OffsetText;
    for (const FVector& Off : Offsets)
    {
        OffsetText += FString::Printf(TEXT(" (%.0f,%.0f)"), Off.X, Off.Y);
    }
    UE_LOG(LogSEPHologram, Warning,
        TEXT("[SEPHologram] nitrogen preview: %d satellite ghost(s), half %.0f uu, offsets%s"),
        SEPHoloSatellites.Num(), SatHalfSize, *OffsetText);
}
