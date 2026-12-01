#pragma once

#include "CoreMinimal.h"
#include "FGConstructDisqualifier.h"            // UFGConstructDisqualifier（节点类型上限提示）
#include "Hologram/FGBuildableHologram.h"
#include "SEPNodeHologram.generated.h"

class UStaticMesh;
class UStaticMeshComponent;
class UMaterialInterface;

/**
 * 节点类型上限的不能建造提示（每一种节点最多可建造25个，
 * 超过25个后，给玩家提示）。
 * 原版建造枪显示的拒绝文案来自 disqualifier 类 CDO 的 mDisqfualifyingText，
 * 所以这里建一个自己的子类把文案写死。加进全息图后原版会自动：阻止建造 + 显示文案。
 */
UCLASS()
class USEPSepNodeLimitDisqualifier : public UFGConstructDisqualifier
{
    GENERATED_BODY()

public:
    USEPSepNodeLimitDisqualifier();
};

/**
 * 氮气资源井场的共享参数（ ：全息投影也是随机的，放置出来的要和全息投影一致）。
 *
 * 为什么必须抽成一份：预览（全息图）和实际建造（buildable）原来是两套写死的数字，
 * 一旦其中一边改了另一边就开始骗人。这里做成唯一数据源，两边都调同一组函数：
 * · `GenerateSatelliteOffsets()` —— 生成卫星偏移（角度/距离全随机、拒绝采样保证不重叠、夹进 7×7）
 * · `ConsumeHoloLayout()` —— 建造时取全息图刚刚摆出的那一组，保证看到什么造出什么
 */
namespace SEPNitroField
{
    /** 卫星数量。 */
    constexpr int32 SatelliteCount = 4;

    /** 7×7 个地基 = 5600uu 见方 ⇒ 中心到场地边缘 2800uu。 */
    constexpr float HalfSize = 2800.f;
    /** 卫星中心到主节点的距离范围（主节点 1:1 后半径约 1576uu，所以不能小于 ~1900）。 */
    constexpr float SatelliteMinRadius = 1900.f;
    constexpr float SatelliteMaxRadius = 2600.f;

    /**
 * 生成 4 个卫星相对主节点的随机偏移（数量见 SatelliteCount）。
 * @param SatelliteHalfSize 卫星网格自身的水平半径（用来保证外沿不越出 7×7 场地）
 */
    void GenerateSatelliteOffsets(float SatelliteHalfSize, TArray<FVector>& OutOffsets);

    /**
 * 把单个偏移夹进 7×7 场地（已扣掉卫星自身半径与边线余量）。
 * 建造物按 yaw 旋转移位之后要再夹一次，否则转到 45° 时角落会越界。
 */
    void ClampOffsetToField(FVector& InOutOffset, float SatelliteHalfSize);

    /**
 * 取全息图最后一次摆出的布局（位置对得上才返回 true），**取到即消费** ——
 * 下一次建造必须重新随机（每次建造卫星间距都不一样）。
 */
    bool ConsumeHoloLayout(const FVector& NearLocation, TArray<FVector>& OutOffsets);
}

/**
 * SEP 资源节点专用的放置全息图。
 *
 * 为什么必须有这个类（ 根因）：
 * 原版 `UFGBuildDescriptor::GetHologramClassInternal()` 默认返回**空**，
 * 建造枪拿不到全息图 → 菜单里那一格画不出来（看到的就是一排空白灰框）。
 *
 * 放置规则（ 定）：
 * 只能建在**平整的地基**上。其它位置（自然地面 / 海面 / 已放节点顶 / 斜坡 / 歪地基）
 * 一律不允许 —— 全息图变红并隐藏，玩家一眼就知道这里不能建。
 *
 * 预览一致性（ 全息投影和原版的不一致）：
 * 全息图的网格默认是从 buildable 的 CDO 抄来的（永远是铁矿石那个），
 * 而实际放下去是当前资源的样子。这里改成**按当前配方换网格**，做到看到什么就放到什么。
 *
 * 深夜（修选配方即崩溃）：
 * 崩溃栈 `AFGHologram::SetupComponent -> UFGHologramMaterialOverrideIdentifier::
 * ApplyHologramMaterialOverrides -> GetAssetUserData()` 说明：
 * 原版会把 buildable 上的每个 **UMeshComponent** 复制到全息图上，复制时对
 * 网格资产上挂的材质覆盖数据逐个做类型查询 —— 我们那个运行时换网格的组件
 * 在这条路上是野指针（AV）。
 * 解法（一次到位，不跟原版这条路径纠缠）：
 * · 全息图**不复制任何网格组件**（见 SetupComponent 覆盖），
 * · 预览网格由全息图**自己新建**（SEPHoloMesh），网格/缩放/偏移完全自己算。
 * 好处：预览与实物的对齐规则永远一致，也不会再被原版的材质覆盖逻辑碰到。
 */
UCLASS()
class ASEPSepNodeHologram : public AFGBuildableHologram
{
    GENERATED_BODY()

public:
    ASEPSepNodeHologram();

    /**
 * 放置位置校验。返回 false ⇒ 建造枪把那格判成不可建造（全息图变红/隐藏，不能按左键）。
 *
 * 全部满足：
 * ① 打中的是 `AFGBuildableFoundation`（原版地基）；
 * ② 不是斜坡（`AFGBuildableRamp` 也是 foundation 子类，必须单独排除）；
 * ③ 这块地基本身是水平的（actor 的 Up 与世界上方夹角极小）；
 * ④ 命中面本身接近水平（挡住打在地基侧面/棱边的情况）。
 * ⑤ 例外：打中的是**已经放好的 SEP 节点**时放行 —— 否则自己的节点会挡住射线，
 * 导致建造枪不更新位置，新节点全堆在第一个位置。
 */
    virtual bool IsValidHitResult(const FHitResult& hitResult) const override;

    /**
 * 每帧放置更新：检查该节点类型是否已建满 25 个。
 * 超限时挂自己的 disqualifier（原版自动阻止建造并显示提示文案）。
 * 放在 Super 之后 —— 原版每帧会重置 disqualifier 列表，这里随后补挂才不会被清掉。
 */
    virtual void UpdateHologramPlacement(const FHitResult& hitResult) override;

    virtual void PostHologramPlacement(const FHitResult& hitResult, bool callForChildren) override;

protected:
    /**
 * 不复制 buildable 上的网格组件（修崩溃）。
 * 原版在这里会对复制出来的每个 UMeshComponent 调
 * `UFGHologramMaterialOverrideIdentifier::ApplyHologramMaterialOverrides()`，
 * 那一步在我们运行时换网格的组件上是野指针访问（EXCEPTION_ACCESS_VIOLATION，
 * 崩溃点）。
 * 原版官方注释写明 duplicator 可以选择不复制某个组件，返回 nullptr 即可。
 * 其余组件（根节点等）照常交给父类处理，不影响放置判定。
 */
    virtual USceneComponent* SetupComponent(
        USceneComponent* attachParent,
        UActorComponent* componentTemplate,
        const FName& componentName,
        const FName& attachSocketName) override;

    /**
 * （建造的时候不是全息投影模式）：
 * 预览网格是我们自己 NewObject 出来的，**不在原版全息图的组件清单里**，
 * 所以原版的 `SetMaterialState()` 扫不到它 ⇒ 它一直显示网格自带的实体材质。
 * 这里覆写：先让原版照常处理它认识的组件，再给我们自己的网格补一遍材质 + stencil。
 *
 * 最终（全息预览，和矿点实体对不对，的两者都一致）：
 * 把两件事拆开就同时成立了 ——
 * · 网格本体材质：**能建时用实体同一份原生材质**（= 放下去以后的样子），
 * 不能建时换全息红材质当错误提示；
 * · 高亮：custom depth + stencil 两种情况都常开（原版那层全息描边一直在）。
 * 以前两者看着不一致不是几何问题（里全息/实体都是 scale 0.70、offset Z 39.02），
 * 是半透明全息材质把背面石片也透出来、轮廓又带发光 ⇒ 预览显大显鼓。
 */
    virtual void SetMaterialState(EHologramMaterialState state) override;

private:
    /**
 * 节点类型上限检查（每一种节点最多可建造25个）。
 * 按 SEPNodeResourceKey（资源类型，不区分纯度）统计世界里已存在的 SEP 节点，
 * ≥25 时挂 USEPSepNodeLimitDisqualifier（原版阻止建造 + 给玩家显示提示）。
 * 已挂过就不重复挂（防每帧往 mConstructDisqualifiers 里堆积重复项）。
 */
    void SEPCheckNodeTypeLimit();

    /** 该资源节点是否已经挂过上限 disqualifier（防每帧重复添加）。 */
    bool SEPNodeLimitDisqAdded = false;

    /** 给自己新建的预览网格套上全息材质（原版不会管它）。 */
    void SEPForceHoloMaterialOnOwnMesh(EHologramMaterialState state);

    /** 给玩家/一个为什么这里不能建的原因（每次切换只打一条，不刷屏）。 */
    FString SEPExplainInvalidHit(const FHitResult& hitResult) const;

    /** 按当前配方的资源换掉全息图网格（只做一次）。 */
    void SEPApplyRecipeMesh();

    /** 懒创建全息图自己的预览网格（不依赖从 buildable 复制）。 */
    UStaticMeshComponent* SEPEnsureHoloMesh();

    /**
 * 氮气的卫星预览（幽灵网格）。
 * ：建造氮气节点时只有一个节点，无其他节点——
 * 氮气实际是 1 主 + 3 卫星，预览必须把卫星也画出来，否则看不出占用多大一片。
 */
    void SEPBuildHoloSatellites(FName ResourceKey);

    /**
 * 修预览节点悬空：找**脚下**地基/平台顶面当地面。
 * 最终方案（第三版，依旧悬空）：**向下打射线**，取命中点 Z。
 * ① 只认地基/平台命中（`AFGBuildableFoundation`）为优先；
 * ② 轻量化（合并）地基命中的是 `AAbstractInstanceManager`，命中点 Z 同样是真实顶面 ⇒ 取最高的非节点命中兜底；
 * ③ 资源节点 / 自建节点建造物**不算地面**（它们也是 AFGBuildable，以前正是被当地面抬到人家头顶）；
 * ④ 6000uu 内什么都没打到才退回 actorZ（并打）。
 * 为什么不用扫 AFGBuildableFoundation：实证地面全部回退成 `actorZ`
 * （`ground=450(actorZ)` / `ground=597(actorZ)`），网格贴着半空的 actor ⇒ 永远悬空。
 * 每帧调用，按变化量节流（`SEPHoloLastGroundZ`）。
 */
    float SEPFindHoloGroundZ() const;

    /** 上次记录的射线地面Z（每帧调用，只在变化 >25uu 时打，避免刷屏）。 */
    mutable float SEPHoloLastGroundZ = -FLT_MAX;

    /** 重考：记住上次成功落到的地面 Z，作为射线/地基都失效时的兜底（绝不用半空 actorZ）。 */
    mutable float SEPHoloMemGroundZ = 50.f;

    /** 诊断节流：上次打印脚下到底是什么的时间（秒）。 */
    mutable double SEPHoloLastDiagTime = -100.0;

    /**
 * 把某个预览网格的最低点压到地面（GroundZ），**幂等**：
 * 每次都从 `BaseOffset`（外观表里那个 Visual.Offset）重新算，按相对 Z 减差，
 * 所以每帧调用不会累积漂移。这样建造枪把 actor 抬/降时，预览始终贴着地基。
 */
    void SEPGroundHoloMesh(UStaticMeshComponent* Mesh, const FVector& BaseOffset, float GroundZ);

    /** 每帧把所有预览网格（主 + 氮气卫星）重新贴地（actor 每帧在动）。 */
    void SEPGroundHoloPreview();

    UPROPERTY()
    TArray<TObjectPtr<UStaticMeshComponent>> SEPHoloSatellites;

    /** 贴地基准：外观表里的原始相对偏移（每帧从这里重算，避免累积漂移）。 */
    FVector SEPHoloBaseOffset = FVector::ZeroVector;

    /** 氮气卫星各自的贴地基准偏移（与 SEPHoloSatellites 一一对应）。 */
    TArray<FVector> SEPHoloSatBaseOffsets;

    /** 贴地节流：上次打印时的位移量（每帧调用，避免刷屏）。 */
    float SEPHoloLastLogDelta = 1.0e9f;

    /** 全息图自己的预览网格（运行时新建，不是 ctor 子对象 ⇒ 复制阶段不存在）。 */
    UPROPERTY()
    TObjectPtr<UStaticMeshComponent> SEPHoloMesh;

    /**
 * 上一次已经应用到预览网格上的资源 key。
 * 修全息投影显示成铁矿石：原来用一次性 bool，首次拿不到配方
 * 或外观解析失败就永久锁死；改成按 key 比对 —— 换配方/换纯度会重新建网格。
 */
    FName SEPAppliedKey;

    /**
 * 上一次给预览网格刷材质时的不可建状态（-1 = 还没刷过）。
 * ：全息要和实体一致，而不是全息一个材质、放出来又是另一个材质
 * ⇒ 能建时预览网格套**资源原生材质**（与实体完全同一个来源），
 * 不能建时才套全息红材质当错误提示。
 * 二次（全息投影时是实体的样子，而非蓝图样子）：
 * 材质现在**每帧无条件重设**（SetMaterial 对同材质有内部早退，不会反复重建渲染状态），
 * 这个变量只用来给诊断节流，不再用于短路。
 */
    int8 SEPHoloLastInvalid = -1;

    /** 诊断用：上一次打时每槽最终生效材质的拼串，变了才再打一条。 */
    FString SEPHoloLastSlotDesc;

    /** 该资源的原生材质（= 实体 `SEPApplyPreviewMesh` 用的同一份），能建时套回去。 */
    UPROPERTY()
    TArray<TObjectPtr<UMaterialInterface>> SEPHoloMaterials;
};
