#pragma once

#include "CoreMinimal.h"

class UStaticMesh;
class UMaterialInterface;

/**
 * 一个资源节点的外观：网格 + 材质 + 相对 actor 原点的偏移。
 * 建造物（AFGSEPNodeBuildable）和全息图（ASEPSepNodeHologram）**必须用同一份**，
 * 否则预览和实物长得不一样（ 报的全息投影与实物不一致）。
 */
struct FSEPNodeVisual
{
    UStaticMesh* Mesh = nullptr;
    TArray<UMaterialInterface*> Materials;
    FVector Offset = FVector::ZeroVector;

    /**
 * 水平缩放：把所有节点统一压到一个地基以内（ ：
 * 所有资源节点只占用一个地基大小即可大部分矿物资源节点太大了）。
 */
    float Scale = 1.f;

    /**
 * 额外的高度缩放（只作用于 Z）。
 * ：SAM 节点太厚了—— 球状晶簇等比缩到节点尺寸后仍然像座小山，
 * 只压高度不改水平尺寸，才是薄而不是小。
 */
    float ScaleZ = 1.f;

    /** 实际应用的缩放（水平 Scale / 高度 Scale*ScaleZ）。 */
    FVector Scale3D() const { return FVector(Scale, Scale, Scale * ScaleZ); }

    /** 来源描述，只用于（NodeData 名 / 资产路径）。 */
    FString Source;

    bool IsValid() const { return Mesh != nullptr; }
};

/**
 * 按资源 key 解析节点外观。
 *
 * 数据来源优先级：
 * ① 原版 NodeData（`/Game/FactoryGame/-Shared/Blueprint/ResourceNodes/*NodeData`）；
 * ② 原版蓝图自带的网格（例：间歇泉 `BP_ResourceNodeGeyser` 的静态网格组件）；
 * ③ 显式指定的原版静态网格（生物质 / 菌丝体这类原版没有节点模型的）；
 * ④ 都找不到 → 用石灰石节点兜底。
 *
 * 修正：氮气原来借石灰石外观，其实原版有 `NitrogenGasNodeData`。
 */
bool SEPFindNodeVisual(FName ResourceKey, FSEPNodeVisual& OutVisual);

/**
 * 网格底面贴在原点上的偏移修正。
 * 原版 `mPositionOffset` 的语义是网格相对节点位置的补偿，但部分资源这么摆会悬空；
 * 这里做单向修正：底面高于原点就拉下来坐到地面，本来就陷进去则不动。
 *
 * @param ScaleXY 水平缩放（只用于 XY 几何中心对齐，**不许**混入 Z 缩放）
 * @param ScaleZ 高度缩放（只用于 Z 底面贴地/下沉）
 */
FVector SEPAlignOffsetToGround(const FVector& VanillaOffset, const UStaticMesh* Mesh,
                               float ScaleXY = 1.f, float ScaleZ = 1.f);
