#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "Resources/FGResourceNode.h"   // EResourcePurity / EResourceAmount（纯度三档要用）
#include "SEPResourceNodes.generated.h"

class AFGResourceNode;
class UFGSchematic;
class AFGCharacterPlayer;

/**
 * 一个资源节点的定义 —— 对应桌面《海上工厂设计草案》资源节点解锁里程碑那一节。
 *
 * 设计草案 + 追加规则：
 * * 资源节点建造费用统一 100（矿物）；T0 免费，且开工时**每种各发 100 个（1 组）**；
 * * **生物质挪到 T0**，与石灰石/铁矿石/铜矿石并排；
 * * **纯度规则：只有生物质是中纯（Normal）单个；其余全部三种纯度**
 * （不纯/普通/纯净）——石油、氮气将来加入时也是三纯；
 * * 石油 / 氮气 **暂不加入**（代码里注释保留）；
 * * 资源节点**必须在里程碑里手动解锁**才会创建，不随里程碑完成自动生成。
 */
USTRUCT(BlueprintType)
struct FSEPResourceNodeDef
{
    GENERATED_BODY()

    /** 稳定 key（ / 存档 / 蓝图都用它）。 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|ResourceNode")
    FName Key;

    /** 中文显示名（设计草案里的叫法）。 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|ResourceNode")
    FString DisplayName;

    /** 解锁它的 HUB 里程碑档位：0=T0 … 8=T8。 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|ResourceNode")
    int32 MilestoneTier = 0;

    /** 产出的原版资源描述符（完整对象路径）。 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|ResourceNode")
    FString ResourceClassPath;

    /** 建造消耗（设计草案里 T0 为 0；T1 起改用能量碎片计价，见 CostShardAmount）。 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|ResourceNode")
    int32 BuildCost = 100;

    /**
 * 解锁这一个节点要花的**能量碎片**数量（ 定：费用载体＝能量碎片）。
 * T0 固定 0（免费手动解锁）；T1~T3=1，T4~T6=2，T7~T8=3 —— 故意定得很低，
 * 明确只在背包里扣、不够就只报不扣。
 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|ResourceNode")
    int32 CostShardAmount = 0;

    /**
 * 是否出三种纯度（不纯 / 普通 / 纯净）。
 * 规则：**只有生物质是 false**（只出中纯），其余全 true。
 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|ResourceNode")
    bool bThreePurities = true;

    /** 新增 7 矿只有一种纯度，即低纯：true=只解锁低纯一档。 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|ResourceNode")
    bool bSEPNewMine = false;

    /**
 * 用哪个原版节点类：
 * false -> AFGResourceDeposit（矿石沉积物，矿石类资源都用它）
 * true -> AFGResourceNodeGeyser（间歇泉专用，不然长得像矿石堆）
 * 两个都是 SDK 里 UCLASS() 非 abstract 的子类，可直接 SpawnActor。
 */
    UPROPERTY(BlueprintReadOnly, Category = "SEP|ResourceNode")
    bool bGeyserNode = false;
};

/**
 * 加载原版物品描述符类（`Desc_XXX`）。
 *
 * 必须走这里，不要直接 `LoadClass`（ 的致命坑）：
 * 原版 `Desc_XXX` 是**蓝图资产**，`LoadClass<...>(nullptr, "/Game/A/Desc_X.Desc_X")`
 * 取到的是 `UBlueprint` 而不是 `UClass` ⇒ 直接返回 nullptr。
 * 症状：运行时**所有**资源加载全灭 —— 商店 0 商品、建造条目 0、里程碑图标 0、
 * 解锁 `recipe available=NO`、`grant: could not load`。
 * （同项目 Smart_Factory 一直用的是带 `_C` 的路径，如
 * `/Game/.../Desc_CrystalShard.Desc_CrystalShard_C`，所以它从没踩到。）
 *
 * 本函数按 ① 原样 → ② 追加 `_C` → ③ 补全 `Package.ShortName_C` 三重尝试，
 * 已经带 `_C` 的路径第一步就命中，不会重复追加。
 *
 * @param AssetPath 形如 `/Game/FactoryGame/Resource/RawResources/Stone/Desc_Stone.Desc_Stone`
 * @return 描述符 UClass；全都失败返回 nullptr（只返回空，不崩）
 */
UClass* SEPLoadItemClass(const FString& AssetPath);

/**
 * 矿点资源类专用加载：生物质 / 菌丝体返回 SEP 自建的资源描述符。
 *
 * 为什么不能直接用表里的 `ResourceClassPath`：
 * 原版 `Desc_GenericBiomass` / `Desc_Mycelia` 只是普通 `UFGItemDescriptor`，
 * 而资源节点的 `mResourceClass` 是 `TSubclassOf<UFGResourceDescriptor>`，
 * 读的时候有运行期类型校验（SubclassOf.h:110）⇒ 存进去也永远读出 nullptr
 * ⇒ 矿机放不上、界面显示 N/A（纯）、手挖也废。
 * ⇒ 这两个 key 改指向 `USEPSepBiomassResource` / `USEPSepMyceliaResource`
 * （真正的 `UFGResourceDescriptor` 子类，见 SEPNodeResourceDescriptors.h）。
 * 其余 key 行为完全不变（仍然按表里的资产路径加载）。
 */
UClass* SEPLoadNodeResourceClass(FName ResourceKey);

/**
 * 资源节点 / 里程碑子系统。
 *
 * 职责：
 * 1. 持有设计草案的 T0~T8 资源节点表（GetTable / Find）；
 * 2. 监听 HUB 里程碑购买 -> 把该档位标记为已解锁（待手动解锁节点）；
 * 3. T0 完成（跳过开局）时给玩家发放 T0 几种矿各 100 个；
 * 4. 玩家手动解锁时创建节点（CreateNodesForTier / CreateNode）。
 *
 * 仍在等建筑：解锁蓝图、建造消耗扣除、里程碑 UI 上的解锁按钮。
 */
UCLASS()
class USEPResourceNodeSubsystem : public UWorldSubsystem
{
    GENERATED_BODY()

public:
    virtual void OnWorldBeginPlay(UWorld& InWorld) override;

    /** 设计草案的完整资源节点表（顺序即 T0→T8）。 */
    static const TArray<FSEPResourceNodeDef>& GetTable();

    /**
 * 世界是否是我们这张海岛图（SEP 海图）。
 *
 * 判据（与 SEPEnvironmentSubsystem 完全一致，双保险）：
 * ① 世界里有打 `SEPEnvSun` 标签的 actor（我们海图的环境太阳）；
 * ② 地图名/包路径含 `SeaLevel` 或 `/SEP/`。
 *
 * public：SEPWorldModule 在 CONSTRUCTION 阶段用它门控里程碑/商店的注册，
 * 确保原版地图零污染（不注册任何 SEP 里程碑/商店条目）。
 */
    static bool IsSepWorld(UWorld& World);

    /** 按 key 查表，找不到返回 nullptr。 */
    static const FSEPResourceNodeDef* Find(FName Key);

    /**
 * 创建单个资源节点（UI/控制台手动解锁走这里）。
 * @return 创建出来的节点；资源类加载失败时返回 nullptr（只记，不崩）。
 */
    AFGResourceNode* SpawnResourceNode(FName Key, const FVector& Location,
                                       EResourcePurity Purity);

    /** 该 key 是否已经创建过（任意纯度）。 */
    UFUNCTION(BlueprintPure, Category = "SEP|ResourceNode")
    bool HasNodeBeenCreated(FName Key) const;

    /** 该资源是否已被 SEP 里程碑解锁（= 允许创建节点）。 */
    UFUNCTION(BlueprintPure, Category = "SEP|ResourceNode")
    bool IsResourceUnlocked(FName Key) const { return UnlockedResources.Contains(Key); }

    /** 该里程碑档位是否已经购买（调试用；正式解锁判据是 IsResourceUnlocked）。 */
    UFUNCTION(BlueprintPure, Category = "SEP|ResourceNode")
    bool IsTierUnlocked(int32 Tier) const { return UnlockedTiers.Contains(Tier); }

    /**
 * 解锁一批资源的**建造枪条目**（= 加进原版配方管理器可用列表），
 * 并按规则**每种各发 100 个**对应资源（石油/氮气 100 桶）。
 *
 * 不再直接在世界里生成节点 —— ：
 * 节点要在玩家建造枪页面能看见，且可以自由选择建造纯度，
 * 节点由玩家自己用建造枪放。
 */
    UFUNCTION(BlueprintCallable, Category = "SEP|ResourceNode")
    int32 CreateNodesForKeys(const TArray<FName>& Keys);

    /** 手动解锁整档：解锁该档位所有资源的建造条目。 */
    UFUNCTION(BlueprintCallable, Category = "SEP|ResourceNode")
    int32 CreateNodesForTier(int32 Tier);

    /** 手动解锁单个资源的建造条目（三种纯度一起）。 */
    UFUNCTION(BlueprintCallable, Category = "SEP|ResourceNode")
    int32 CreateNodesForResource(FName Key);

    /**
 * T0 开局物资：T0 那几种矿**各发 100 个（1 组）**到玩家背包。
 * 设计草案：T0 无需任何费用解锁：石灰石/铁矿石/铜矿石【解锁后自动发放 100 矿石】，
 * 生物质挪到 T0 后同样发 100。
 * @return 实际发出去的堆数
 */
    UFUNCTION(BlueprintCallable, Category = "SEP|ResourceNode")
    int32 GrantT0StartingResources();

private:
    /** 里程碑购买回调：只关心 EST_Milestone，按 mTechTier 标记已解锁。 */
    UFUNCTION()
    void HandleSchematicPurchased(TSubclassOf<UFGSchematic> PurchasedSchematic,
                                  AFGCharacterPlayer* PurchaseInstigator);

    /** T0 完成（引导教程完成）。 */
    UFUNCTION()
    void HandleTutorialCompleted();

    /** 开场序列被跳过（也是跳过开局的一种走法）。 */
    UFUNCTION()
    void HandleIntroSkipped();

    /**
 * 尝试绑定所有委托（里程碑购买 + T0 完成/跳过）。
 * AFGSchematicManager / AFGTutorialIntroManager 都是 AFGSubsystem，由 GameMode 在
 * BeginPlay 期间 spawn，可能比 WorldSubsystem 的 OnWorldBeginPlay **更晚**出现；
 * 直接绑会静默失效（这类时机错了就一声不响不生效的坑本项目踩过多次）。
 * 所以用短周期定时器重试，全部绑上就停。
 */
    bool TryBindHooks();

    /** 重试绑定的定时器句柄。 */
    FTimerHandle BindRetryTimer;

    /** 补回老存档里被旧代码删掉的可用配方的重试定时器（跑成功一次就自清）。 */
    FTimerHandle RecipeRepairTimer;

    /** 一个档位里第 Index 个节点的摆放位置（调试用直接生成节点时的确定性摆放）。 */
    static FVector NodeLocationFor(int32 Tier, int32 Index);

    /**
 * 给玩家发一批资源（每种 Amount 个）。
 * ：T1到T9解锁的初始只发放100矿/石油氮气发放 100 桶。
 * @return 实际发出去的堆数
 */
    int32 GrantUnlockResources(const TArray<FName>& Keys, int32 Amount);

    /** 取本地玩家背包（拿不到返回 nullptr）。 */
    class UFGInventoryComponent* GetPlayerInventory() const;

    /** 已创建节点的 id（Key#纯度），防止重复 spawn。 */
    UPROPERTY()
    TSet<FName> CreatedNodeIds;

    /**
 * 已经**发放过初始物资**的资源 key。
 * 用来防重复发放：T0 资源在教程完成 / 跳过开局时发一次，
 * 再买免费的 T0 里程碑时不能又发一次。
 */
    UPROPERTY()
    TSet<FName> GrantedResources;

    /**
 * 已被 SEP 里程碑解锁的资源 key（真正的解锁判据）。
 * ：在里程碑里手动解锁+T1~T8 每个矿一个里程碑
 * +T0 的四个合并成一个里程碑⇒ 按 key 解锁，T0 一次解锁四个。
 */
    UPROPERTY()
    TSet<FName> UnlockedResources;

    /** 已购买的原版里程碑档位（只做调试/，不参与解锁判定）。 */
    UPROPERTY()
    TSet<int32> UnlockedTiers;

    /** 是否是 SEP 地图（非 SEP 地图一律 no-op）。 */
    bool bIsSepWorld = false;

    /** 里程碑购买委托是否已绑上。 */
    bool bSchematicBound = false;

    /** 引导管理器（T0 完成 / 跳过）委托是否已绑上。 */
    bool bIntroBound = false;

    /** 原版石油井 / 增压器是否已从建造枪菜单隐藏（只做一次）。 */
    // 已废弃删除：不再隐藏任何原版建筑（全部开放、可见、可建）。

    /** T0 开局物资是否已经发过（一次会话内只发一次）。 */
    bool bT0ResourcesGranted = false;

    /**
 * ：要在里程碑里手动解锁。
 * ⇒ 默认 **false**：里程碑购买只把档位标记为已解锁，节点等玩家手动解锁时才创建。
 * 调成 true 则退回旧的里程碑完成即自动创建行为（仅调试用）。
 */
    UPROPERTY(EditAnywhere, Category = "SEP|ResourceNode")
    bool bAutoCreateOnMilestone = false;
};
