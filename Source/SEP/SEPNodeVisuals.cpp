#include "SEPNodeVisuals.h"

#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/Blueprint.h"
#include "Materials/MaterialInterface.h"
#include "UObject/UObjectGlobals.h"

#include "Resources/FGResourceNodeManager.h"   // UFGResourceNodeData / FNodeMeshOverrides

DEFINE_LOG_CATEGORY_STATIC(LogSEPNodeVisuals, Log, All);

namespace
{
    const TCHAR* GSEPNodeDataDir = TEXT("/Game/FactoryGame/-Shared/Blueprint/ResourceNodes/");

    /** 原版 BP 里自带网格的节点（间歇泉没有 NodeData，模型在蓝图里）。 */
    const TCHAR* GSEPGeyserBlueprintPath =
        TEXT("/Game/FactoryGame/Resource/BP_ResourceNodeGeyser.BP_ResourceNodeGeyser_C");

    /**
 * 氮气（ 第二轮修正）：之前想从 `BP_FrackingCore` 蓝图 CDO 上取网格，
 * **取不到**（`fracking core blueprint has no static mesh -> fallback`）——
 * 蓝图的网格是构造脚本里挂的，CDO 上没有 UStaticMeshComponent 带 mesh。
 * 改为直连原版资源井自身的网格资产（AssetRegistry 扫出来的真名）：
 * 主节点 = SM_FrackingNode_Mid_01 + 材质 MI_FrackingNode_Mid_Nitrogen_01
 * 卫星 = SM_FrackingNode_Small_01 + 材质 MI_FrackingNodes_Nitrogen_Small
 * 这两个就是原版世界里那个中间一块裂开的岩锥、四周 4 个小喷口的样子。
 * （路径分别写在 StaticMeshPathFor / MaterialOverrideFor 里）
 */

    /** 资源 -> 原版 NodeData 名。没有条目 = 原版没有这个节点的 NodeData。 */
    const TCHAR* NodeDataNameFor(FName Key)
    {
        static const TMap<FName, const TCHAR*> Map = []()
        {
            TMap<FName, const TCHAR*> M;
            M.Add(FName(TEXT("Limestone")), TEXT("LimestoneNodeData"));
            M.Add(FName(TEXT("Iron")),      TEXT("IronNodeData"));
            M.Add(FName(TEXT("Copper")),    TEXT("CopperNodeData"));
            M.Add(FName(TEXT("Coal")),      TEXT("CoalNodeData"));
            M.Add(FName(TEXT("SAM")),       TEXT("SAMNodeData"));
            M.Add(FName(TEXT("Quartz")),    TEXT("QuartzNodeData"));
            M.Add(FName(TEXT("Caterium")),  TEXT("CateriumNodeData"));
            M.Add(FName(TEXT("Sulfur")),    TEXT("SulfurNodeData"));
            M.Add(FName(TEXT("Bauxite")),   TEXT("BauxiteNodeData"));
            M.Add(FName(TEXT("Uranium")),   TEXT("UraniumNodeData"));
            M.Add(FName(TEXT("Oil")),       TEXT("LiquidOilNodeData"));
            // 氮气在原版是有资源节点数据的（资源井），不用再借石灰石。
            M.Add(FName(TEXT("Nitrogen")),  TEXT("NitrogenGasNodeData"));
            // ：矿要和原版差别很大——推翻 统一借铁矿壳旧，
            // 每个矿借**对应原版矿自己的节点网格**（形状完全不同，一眼区分；材质同步各自矿）：
            // 锌（闪锌矿） -> 铜矿壳（橙红矿簇）
            // 钛（钛铁矿） -> 铝土矿壳（灰红岩块）
            // 镁（菱镁矿） -> 石灰石壳（奶白岩）
            // 镭（放射性） -> 铀矿壳（放射性矿脉）
            // 深钇（死寂宇宙）-> SAM 壳（外星晶簇）
            // 星尘（新生宇宙）-> 钦金壳（碎晶发光）
            M.Add(FName(TEXT("Zinc")),       TEXT("CopperNodeData"));
            M.Add(FName(TEXT("Titanium")),   TEXT("BauxiteNodeData"));
            M.Add(FName(TEXT("Magnesium")),  TEXT("LimestoneNodeData"));
            M.Add(FName(TEXT("Radium")),     TEXT("UraniumNodeData"));
            M.Add(FName(TEXT("DeepYttrium")),TEXT("SAMNodeData"));
            M.Add(FName(TEXT("Stardust")),   TEXT("CateriumNodeData"));
            return M;
        }();
        return Map.FindRef(Key);
    }

    /**
 * 六矿专属配色：网格借铁矿，材质借观感最接近的原版矿NodeData 的 MT_Node 材质。
 * 对照设计表六矿外观页（ ，镭矿外观残留的 Chromite 已更正为沥青铀矿）：
 * 锌（闪锌矿 黑至红黑） -> 铜矿材质（橙红-棕黑）
 * 钛（钛铁矿 暗灰黑） -> 铝土材质（灰红，避免和 T0 铁矿混淆）
 * 镁（菱镁矿 奶白浅黄） -> 石灰石材质（奶白-浅灰）
 * 镭（铁黑至棕黑） -> 煤材质（纯黑块状）
 * 深钇（近黑深灰+绿脉纹）-> SAM 材质（外星晶簇，深底）
 * 星尘（深蓝紫+亮点） -> 钦金材质（碎晶面带亮点）
 * 正式模型/材质按设计表物品资产与建模页后续单独做，届时只改本函数。
 */
    const TCHAR* MaterialNodeDataFor(FName Key)
    {
        static const TMap<FName, const TCHAR*> Map = []()
        {
            TMap<FName, const TCHAR*> M;
            M.Add(FName(TEXT("Zinc")),       TEXT("CopperNodeData"));
            M.Add(FName(TEXT("Titanium")),   TEXT("BauxiteNodeData"));
            M.Add(FName(TEXT("Magnesium")),  TEXT("LimestoneNodeData"));
            M.Add(FName(TEXT("Radium")),     TEXT("UraniumNodeData"));
            M.Add(FName(TEXT("DeepYttrium")),TEXT("SAMNodeData"));
            M.Add(FName(TEXT("Stardust")),   TEXT("CateriumNodeData"));
            return M;
        }();
        return Map.FindRef(Key);
    }

    /** 原版没有 NodeData 的资源 -> 直接指定的原版静态网格。 */
    const TCHAR* StaticMeshPathFor(FName Key)
    {
        static const TMap<FName, const TCHAR*> Map = []()
        {
            TMap<FName, const TCHAR*> M;
            // 生物质：原版没有生物质节点，用**生物质物品的模型**（就是游戏里地上那一堆干草树叶，
            // 指定：应该长得跟生物质物品一样）。
            M.Add(FName(TEXT("Biomass")),
                TEXT("/Game/FactoryGame/Resource/Parts/Biomass/Mesh/SM_Biomass_01.SM_Biomass_01"));
            // 草叶：**不换模型，直接复用生物质模型 SM_Biomass_01**
            // （ 定：草节点就是生物质节点的外观，只改名字+产出）。
            M.Add(FName(TEXT("Leaves")),
                TEXT("/Game/FactoryGame/Resource/Parts/Biomass/Mesh/SM_Biomass_01.SM_Biomass_01"));
            // 菌丝体： 晚定直接做成生物质节点那样（薄层立方体），
            // 复用生物质模型 SM_Biomass_01 + 换菌丝体材质（见 MaterialOverrideFor），
            // 与生物质同形、矿机占用时不穿模，仅材质区分。
            M.Add(FName(TEXT("Mycelia")),
                TEXT("/Game/FactoryGame/Resource/Parts/Biomass/Mesh/SM_Biomass_01.SM_Biomass_01"));
            // 间歇泉： 预览+实体都应是圆鼓鼓带蒸汽的石堆。
            // 之前用 `Hotspring_Staligtite_01`（温泉石笋）——实机渲染是一块又扁又宽的岩板，
            // 与真正的间歇泉（圆鼓鼓的白色碳酸钙堆）完全不像，预览和实体都是那块扁板。
            // HotSpring 目录里唯一圆鼓鼓一坨的网格就是 `Hotspring_Blob_01`
            // （Blob = 团块；Staligtite = 石笋；Plateau = 盆地碗），正是图里那个石堆。
            // 全息预览与实体共用本表（SEPFindNodeVisual），改这一处两边一起生效。
            M.Add(FName(TEXT("Geyser")),
                TEXT("/Game/FactoryGame/World/Environment/HotSpring/Mesh/Hotspring_Blob_01.Hotspring_Blob_01"));
            // 氮气：原版资源井的主节点岩锥（材质见 MaterialOverrideFor 换成氮气版）。
            M.Add(FName(TEXT("Nitrogen")),
                TEXT("/Game/FactoryGame/Resource/RawResources/FrackingNode/SM_FrackingNode_Mid_01.SM_FrackingNode_Mid_01"));
            return M;
        }();
        return Map.FindRef(Key);
    }

    /**
 * 尺寸体系（三条合并）：
 * 所有资源节点只占用一个地基大小即可+大部分矿物资源节点太大了
 * + 生物质放大到正常节点大小菌丝体和生物质一样大小
 *
 * ⇒ 统一目标 = **一个地基**（原版地基 8m = 800uu），四周留一点边，取 700uu；
 * 缩放规则分两种，因为两类资源的现状相反：
 * · 原版 NodeData 节点（矿石类）：**只缩不放**（`min(1, 700/RawMax)`）——
 * 它们本来就大，缩到不超地基即可；本来没超的原样不动，观感与原版一致。
 * · 物品模型（生物质/菌丝体）：**显式放大**到 700（明确放大）。
 */
    constexpr float GSEPNodeTargetSize = 700.f;

    /** 节点网格允许的最大边长（一个地基 800uu，留 100uu 边）。 */
    float TargetSizeFor(FName Key)
    {
        if (Key == FName(TEXT("Geyser")))
        {
            // 间歇泉要撑得起一台地热发电机，保持之前定过的 320（原版喷气孔本来就是细高石锥）。
            return 320.f;
        }
        return GSEPNodeTargetSize;
    }

    /**
 * 高度方向的额外系数（只压 Z）。
 * ：SAM 节点太厚了。SAM 原版是球状晶簇，等比缩到 700 后仍像座山，
 * 压到 0.55 高度才像一个平铺在基地上的矿点。
 */
    float ZScaleFor(FName Key)
    {
        if (Key == FName(TEXT("SAM")))
        {
            return 0.55f;
        }
        // ：生物质太厚了→ 先压到 0.7（生物质 ~173uu，
        // 和原版矿石节点一样高）；当场又还不够薄，需要更薄，再压到 0.45
        // ⇒ 生物质 ~111uu，大约原版矿石节点的 65%，观感是摊在地基上的一层资源。
        // ⚠️ 别往上回调：0.7 已被否掉两次。
        // 指令生物质节点厚度砍 75% 成下去：0.45 -> 0.25（即砍掉 75% 厚度）。
        // 生物质保持薄层，配合 raise=0 平贴台面（不沉、可见）。
        if (Key == FName(TEXT("Biomass")))
        {
            return 0.25f;
        }
        // 草叶同生物质：地表有机薄层（草叶节点摊在地基上的一层）。
        if (Key == FName(TEXT("Leaves")))
        {
            return 0.25f;
        }
        // 晚：定菌丝体直接做成生物质节点那样（薄层立方体），就不会有这个问题。
        // ⇒ 菌丝体复用生物质模型 SM_Biomass_01 + 菌丝体材质，形状/厚度与生物质完全一致
        // （ZScale 随生物质 0.25），仅材质区分；与生物质同形、矿机占用时不穿模，节点可见。
        if (Key == FName(TEXT("Mycelia")))
        {
            return 0.25f;
        }
        // 晚（重考）：明确别把整个矿点压扁了。== 保持矿石原高度（不压扁）==，
        // 矿点顶面/形状与原版一致；底部突出由对齐逻辑（贴地基准=模型最底点）平坐在平台顶面处理，
        // 而非靠压扁遮丑。生物质/菌丝体仍保持定的 0.25 薄层不动。
        return 1.0f;
    }

    /**
 * 复用别人模型，只换材质的资源 -> 材质路径。
 * 目前只有菌丝体：模型用生物质的 `SM_Biomass_01`，材质换成菌丝体的 `MI_Mycelia_01`，
 * 于是同一堆东西呈现两种颜色/纹理。
 */
    const TCHAR* MaterialOverrideFor(FName Key)
    {
        // 氮气：主节点网格 SM_FrackingNode_Mid_01 的默认材质是水版
        // （探针 slot0 = MI_FrackingNode_Mid_Water_01），必须换成氮气版，
        // 否则一块灰石头长得像水井。
        if (Key == FName(TEXT("Nitrogen")))
        {
            return TEXT("/Game/FactoryGame/Resource/RawResources/FrackingNode/Material/MI_FrackingNode_Mid_Nitrogen_01.MI_FrackingNode_Mid_Nitrogen_01");
        }
        // 菌丝体：复用生物质模型 SM_Biomass_01（见 StaticMeshPathFor），这里换菌丝体材质，
        // 保持颜色/纹理可区分（ 晚定做成生物质那样立方体，就不会有这个问题）。
        if (Key == FName(TEXT("Mycelia")))
        {
            return TEXT("/Game/FactoryGame/Resource/Parts/Mycelia/Material/MI_Mycelia_01.MI_Mycelia_01");
        }
        return nullptr;
    }

    const FNodeMeshOverrides* LoadNodeDataOverrides(FName Key, UStaticMesh*& OutMesh, FString& OutSource)
    {
        OutMesh = nullptr;
        const TCHAR* DataName = NodeDataNameFor(Key);
        if (!DataName)
        {
            return nullptr;
        }

        const FString Path = FString(GSEPNodeDataDir) + DataName + TEXT(".") + DataName;
        UFGResourceNodeData* NodeData = LoadObject<UFGResourceNodeData>(nullptr, *Path);
        if (!NodeData)
        {
            UE_LOG(LogSEPNodeVisuals, Error, TEXT("[SEPNodeVisual] could not load NodeData %s"), *Path);
            return nullptr;
        }
        const FNodeMeshOverrides* O = NodeData->mNodeMeshOverrides.Find(ENodeMeshType::MT_Node);
        if (!O || !O->mMesh)
        {
            UE_LOG(LogSEPNodeVisuals, Error, TEXT("[SEPNodeVisual] NodeData %s has no MT_Node mesh"), *Path);
            return nullptr;
        }
        OutMesh = O->mMesh;
        OutSource = DataName;
        return O;
    }

    /** 从原版蓝图 CDO 上取第一个有网格的静态网格组件（间歇泉就靠这个）。 */
    UStaticMesh* LoadMeshFromBlueprint(const TCHAR* BlueprintPath, FString& OutSource)
    {
        UClass* Cls = LoadClass<AActor>(nullptr, BlueprintPath);
        if (!Cls)
        {
            UE_LOG(LogSEPNodeVisuals, Error, TEXT("[SEPNodeVisual] could not load blueprint %s"), BlueprintPath);
            return nullptr;
        }

        AActor* CDO = Cls->GetDefaultObject<AActor>();
        if (!CDO)
        {
            return nullptr;
        }

        TArray<UStaticMeshComponent*> Meshes;
        CDO->GetComponents<UStaticMeshComponent>(Meshes);
        for (UStaticMeshComponent* C : Meshes)
        {
            if (C && C->GetStaticMesh())
            {
                OutSource = FString(BlueprintPath);
                return C->GetStaticMesh();
            }
        }
        return nullptr;
    }
}

FVector SEPAlignOffsetToGround(const FVector& VanillaOffset, const UStaticMesh* Mesh,
                               float ScaleXY, float ScaleZ)
{
    if (!Mesh)
    {
        return VanillaOffset;
    }

    const FBoxSphereBounds B = Mesh->GetBounds();
    FVector Offset = VanillaOffset;

    // 修节点放置预览向右侧偏移 15~20uu：
    // 原版 NodeData 的 mPositionOffset.XY 不为零（网格相对资产原点偏了一个方向），
    // 直接套用 ⇒ 预览/实体网格整体右偏。
    // ⇒ XY 把网格几何中心相对资产原点的偏移吃掉：网格中心落在 actor 原点
    // （建造枪按 actor 落点放置，网格中心才对正中点）。
    // ⚠️ 这里只能用**水平缩放 ScaleXY**；用 `Scale*ScaleZ` 复合值会把高度缩放
    // 错误乘到水平修正上（正是之前右偏量被放大的原因）。
    Offset.X -= B.Origin.X * ScaleXY;
    Offset.Y -= B.Origin.Y * ScaleXY;

    // 全抄原版（我们也埋到地基一字不落全抄过来）：
    // **不再把底面拉平到 actor 原点**（那套双向对齐 + 只沉 2~12uu是
    // 不要陷进地基时加的，副作用是**所有矿的岩石都平贴同一高度**）。
    // 现在恢复原版 mPositionOffset 原样（负 Z = 岩石自然半埋进地面，各矿埋深不同
    // -10 / -40 等，观感与原版野外一致）。只保留上面的 XY 中心修正。
    // ⚠️ 节点 actor 原点 = 地基表面 ⇒ mPositionOffset.Z（负值）把岩石压进地基 =
    // 埋入地基效果，正是要的。

    UE_LOG(LogSEPNodeVisuals, Warning,
        TEXT("[SEPNodeVisual] ground align (all-copy): vanilla offset %s kept (mesh %s)"),
        *Offset.ToCompactString(), *Mesh->GetName());
    return Offset;
}

bool SEPFindNodeVisual(FName ResourceKey, FSEPNodeVisual& OutVisual)
{
    OutVisual = FSEPNodeVisual();

    // ① 原版 NodeData
    UStaticMesh* Mesh = nullptr;
    FString Source;
    if (const FNodeMeshOverrides* O = LoadNodeDataOverrides(ResourceKey, Mesh, Source))
    {
        OutVisual.Mesh = Mesh;
        OutVisual.Materials = O->mMaterials;
        OutVisual.ScaleZ = ZScaleFor(ResourceKey);

        // 六矿：网格借铁矿，材质换成各矿专属（见 MaterialNodeDataFor 注释）。
        // 借不到专属材质就保留铁矿材质兜底（节点照常出现，只是颜色不显眼）。
        if (const TCHAR* MatDataName = MaterialNodeDataFor(ResourceKey))
        {
            const FString MatPath = FString(GSEPNodeDataDir) + MatDataName + TEXT(".") + MatDataName;
            if (UFGResourceNodeData* MatData = LoadObject<UFGResourceNodeData>(nullptr, *MatPath))
            {
                if (const FNodeMeshOverrides* MO = MatData->mNodeMeshOverrides.Find(ENodeMeshType::MT_Node))
                {
                    if (MO->mMaterials.Num() > 0)
                    {
                        OutVisual.Materials = MO->mMaterials;
                        Source += TEXT(" +mats:");
                        Source += MatDataName;
                    }
                }
            }
            else
            {
                UE_LOG(LogSEPNodeVisuals, Error,
                    TEXT("[SEPNodeVisual] '%s' material NodeData %s failed to load (keeps iron materials)"),
                    *ResourceKey.ToString(), *MatPath);
            }
        }

        // 只缩不放（ ：大部分矿物资源节点太大了只占用一个地基大小即可）：
        // 原版节点网格是按野外大石头做的，直接 1:1 摆到 8m 地基上会超出方块。
        // 超过一个地基就等比缩到 700uu；本来没超的保持 1:1（观感与原版完全一致）。
        const FBoxSphereBounds B = Mesh->GetBounds();
        const float RawMax = FMath::Max3(B.BoxExtent.X, B.BoxExtent.Y, B.BoxExtent.Z) * 2.f;
        const float Target = TargetSizeFor(ResourceKey);
        OutVisual.Scale = (RawMax > Target && RawMax > 1.f)
            ? FMath::Clamp(Target / RawMax, 0.02f, 1.f)
            : 1.f;

        OutVisual.Offset = SEPAlignOffsetToGround(
            O->mPositionOffset, Mesh, OutVisual.Scale, OutVisual.ScaleZ);
        OutVisual.Source = Source;

        UE_LOG(LogSEPNodeVisuals, Warning,
            TEXT("[SEPNodeVisual] '%s' <- %s raw max %.0f uu -> scale x%.2f (z x%.2f) height %.0f uu"),
            *ResourceKey.ToString(), *Source, RawMax, OutVisual.Scale, OutVisual.ScaleZ,
            B.BoxExtent.Z * 2.f * OutVisual.Scale * OutVisual.ScaleZ);
        return true;
    }

    // ③ 显式指定的原版静态网格（间歇泉石锥 / 生物质 / 菌丝体）
    if (const TCHAR* Path = StaticMeshPathFor(ResourceKey))
    {
        if (UStaticMesh* Explicit = LoadObject<UStaticMesh>(nullptr, Path))
        {
            // 物品模型只有几十厘米，直接放会小得像块石头。按最大边 ≈ 2.2 米放大到节点尺度。
            const FBoxSphereBounds B = Explicit->GetBounds();
            const float MaxSize = FMath::Max3(B.BoxExtent.X, B.BoxExtent.Y, B.BoxExtent.Z) * 2.f;
            const float Target = TargetSizeFor(ResourceKey);
            // 氮气 三次调裁定型（先后：主节点比子节点还小→主节点太小，
            // 增压器放不上去→是不是太厚了点）：
            // 原版 `SM_FrackingNode_Mid_01` = 3152 × 2755 × 428 uu（横向近 4 个地基），
            // 而卫星 `SM_FrackingNode_Small_01` 直径 1256uu。三个约束要同时满足：
            // ① 主节点必须**明显大于**卫星（否则比例反了，第一次的抱怨）；
            // ② 碰撞探针由包围盒派生，太小就放不上增压器（第二次的抱怨）；
            // ③ 不能 1:1 原版那样铺开近 4 个地基（第三次：太厚了点→ 紧接着太大了，也太厚了）。
            // ⇒ 取直径 1700uu（约 2.1 个地基、1.35 倍卫星直径），高度随之降到 ~231uu。
            // ⚠️ 别再改成 700（比卫星小）或 3152（太大太厚），这两个都已被否掉。
            constexpr float GSEPNitroTargetSize = 1700.f;
            const bool bIsNitrogen = (ResourceKey == FName(TEXT("Nitrogen")));
            const float Scale = bIsNitrogen
                ? ((MaxSize > 1.f) ? FMath::Clamp(GSEPNitroTargetSize / MaxSize, 0.05f, 1.f) : 1.f)
                : ((MaxSize > 1.f) ? FMath::Clamp(Target / MaxSize, 0.05f, 12.f) : 1.f);

            OutVisual.Mesh = Explicit;
            OutVisual.Scale = Scale;
            OutVisual.ScaleZ = ZScaleFor(ResourceKey);
            OutVisual.Offset = SEPAlignOffsetToGround(
                FVector::ZeroVector, Explicit, Scale, OutVisual.ScaleZ);
            // 厚度砍 75% 成下去：生物质/菌丝体是地表薄矿层，
            // ZScale 已砍到 0.25。原先这里再额外往地表下压 12uu，会与下方
            // `SEPAlignHologramToGround` / `SEPGroundHoloMesh` 的 `TargetZ = GroundZ` 双重下沉、
            // 且让生物质陷进地基更深。统一交给对齐逻辑处理，这里不再额外下沉。
            OutVisual.Source = FString::Printf(TEXT("%s x%.1f"), Path, Scale);

            if (const TCHAR* MatPath = MaterialOverrideFor(ResourceKey))
            {
                if (UMaterialInterface* Mat = LoadObject<UMaterialInterface>(nullptr, MatPath))
                {
                    OutVisual.Materials.Add(Mat);
                    OutVisual.Source += TEXT(" + ");
                    OutVisual.Source += Mat->GetName();
                }
                else
                {
                    UE_LOG(LogSEPNodeVisuals, Error,
                        TEXT("[SEPNodeVisual] '%s' material override %s failed to load"),
                        *ResourceKey.ToString(), MatPath);
                }
            }
            UE_LOG(LogSEPNodeVisuals, Warning,
                TEXT("[SEPNodeVisual] '%s' uses item mesh %s, auto-scaled x%.2f (raw max size %.0f uu)"),
                *ResourceKey.ToString(), Path, Scale, MaxSize);
            return true;
        }
        UE_LOG(LogSEPNodeVisuals, Error, TEXT("[SEPNodeVisual] could not load mesh %s"), Path);
    }

    // ④ 原版蓝图自带网格（只做兜底，避免又拿到整个温泉盆地）
    if (ResourceKey == FName(TEXT("Geyser")))
    {
        if (UStaticMesh* BPMesh = LoadMeshFromBlueprint(GSEPGeyserBlueprintPath, Source))
        {
            OutVisual.Mesh = BPMesh;
            OutVisual.Offset = SEPAlignOffsetToGround(FVector::ZeroVector, BPMesh);
            OutVisual.Source = Source;
            UE_LOG(LogSEPNodeVisuals, Warning,
                TEXT("[SEPNodeVisual] geyser fell back to the blueprint mesh (whole hot spring basin)"));
            return true;
        }
    }

    // ⑤ 兜底：石灰石节点
    if (LoadNodeDataOverrides(FName(TEXT("Limestone")), Mesh, Source))
    {
        const FNodeMeshOverrides* O =
            [&]() -> const FNodeMeshOverrides*
            {
                const FString P = FString(GSEPNodeDataDir) + TEXT("LimestoneNodeData.LimestoneNodeData");
                if (UFGResourceNodeData* ND = LoadObject<UFGResourceNodeData>(nullptr, *P))
                {
                    return ND->mNodeMeshOverrides.Find(ENodeMeshType::MT_Node);
                }
                return nullptr;
            }();
        OutVisual.Mesh = Mesh;
        // 兜底也遵守只缩不放：本来超地基就缩，没超就 1:1。
        OutVisual.ScaleZ = 1.f;
        if (Mesh)
        {
            const FBoxSphereBounds B = Mesh->GetBounds();
            const float RawMax = FMath::Max3(B.BoxExtent.X, B.BoxExtent.Y, B.BoxExtent.Z) * 2.f;
            const float Target = TargetSizeFor(ResourceKey);
            OutVisual.Scale = (RawMax > Target && RawMax > 1.f)
                ? FMath::Clamp(Target / RawMax, 0.02f, 1.f)
                : 1.f;
        }
        if (O)
        {
            OutVisual.Materials = O->mMaterials;
            OutVisual.Offset = SEPAlignOffsetToGround(
                O->mPositionOffset, Mesh, OutVisual.Scale, OutVisual.ScaleZ);
        }
        OutVisual.Source = TEXT("LimestoneNodeData(fallback)");
        UE_LOG(LogSEPNodeVisuals, Warning,
            TEXT("[SEPNodeVisual] '%s' has no visual of its own -> using limestone look"),
            *ResourceKey.ToString());
        return OutVisual.IsValid();
    }

    return false;
}
