#include "SEPGameInstanceModule.h"
#include "Registry/GameMapRegistry.h"
#include "UObject/SoftObjectPath.h"
#include "Engine/World.h"
#include "Engine/Texture2D.h"            // LoadObject<UTexture2D> —— 选图界面地图图标
#include "SEPLocalize.h"                 // 地图名/出生点文案跟随游戏语言
#include "Containers/Ticker.h"           // ★11-26 延迟加载地图图标（避开启动早期 uversioned 断言）
#include "Misc/CoreDelegates.h"

USEPGameInstanceModule::USEPGameInstanceModule() {
    // Mark as the root module for this mod so SML discovers and loads it.
    bRootModule = true;

    // Build the sea map data asset in code. SML iterates GameMaps at init and registers each
    // entry into the map picker. The referenced .umap (Content/Maps/SeaLevel.umap) is authored
    // in the editor; this asset only carries the metadata + the soft pointer to it.
    USMLGameMapData* SeaMap = NewObject<USMLGameMapData>(this, TEXT("SEP_SeaGameMapData"));

    // Soft path must match the cooked asset: Content/Maps/SeaLevel.umap -> /SEP/Maps/SeaLevel
    SeaMap->MapAsset = TSoftObjectPtr<UWorld>(FSoftObjectPath(TEXT("/SEP/Maps/SeaLevel.SeaLevel")));
    SeaMap->MapName = SEPSepLocalize(TEXT("海洋拓荒"), TEXT("Ocean Outpost"));
    SeaMap->MapDescription = SEPSepLocalize(
        TEXT("一片无垠的汪洋。从中央海上平台起步，在波涛之上重建你的工厂。"),
        TEXT("An endless ocean. Start from the central sea platform and rebuild your factory above the waves."));

    // ★★11-26 23:06 地图图标：延迟加载（不丢图标、也不崩）
    //   11:57 曾把 LoadObject 直接写死 nullptr 修启动崩溃——代价是选图界面退回原版石拱门。
    //   根因：构造函数在 CDO/ProcessNewlyLoadedUObjects 早期，此时同步 LoadObject 新 cook
    //   格式的纹理会触发 CanUseUnversionedPropertySerialization() 断言。
    //   正解：构造期只记下 SeaMap 弱引用，用 FTSTicker 延迟几帧（引擎过了启动窗口）
    //   再加载并回填 MapIcon / LocationIcon。全程不碰 .h（避开 UHT 过时 C2143）。
    {
        TWeakObjectPtr<USMLGameMapData> WeakMap = SeaMap;
        // 返回 false = ticker 自动注销，避开 static handle 竞态。
        FTSTicker::GetCoreTicker().AddTicker(
            FTickerDelegate::CreateLambda([WeakMap](float) -> bool
            {
                if (!WeakMap.IsValid()) { return false; }
                UTexture2D* SeaIcon = LoadObject<UTexture2D>(
                    nullptr, TEXT("/SEP/UI/T_SeaIcon.T_SeaIcon"));
                if (SeaIcon)
                {
                    WeakMap->MapIcon = SeaIcon;
                    if (WeakMap->StartingLocations.Num() > 0)
                    {
                        WeakMap->StartingLocations[0].LocationIcon = SeaIcon;
                    }
                    UE_LOG(LogTemp, Warning, TEXT("[SEP] map picker icon loaded (deferred): /SEP/UI/T_SeaIcon"));
                }
                else
                {
                    UE_LOG(LogTemp, Warning, TEXT("[SEP] map picker icon deferred load FAILED -> SML default"));
                }
                return false;
            }),
            /*Delay=*/1.0f   // 延迟 1 秒，确保引擎已过启动早期断言窗口
        );
    }

    FSMLGameMapStartingLocationData StartLocation;
    StartLocation.DisplayName = SEPSepLocalize(TEXT("中央平台"), TEXT("Central Platform"));
    StartLocation.Description = SEPSepLocalize(
        TEXT("从中央海上平台开始你的拓荒。"),
        TEXT("Begin your outpost on the central sea platform."));
    StartLocation.Difficulty = SEPSepLocalize(TEXT("标准"), TEXT("Standard"));
    StartLocation.PlayerStartTag = FName(TEXT("PlayerStart"));
    // 二次选图预览大图：同上，由延迟 ticker 统一回填 LocationIcon（见上方）。
    SeaMap->StartingLocations.Add(StartLocation);

    GameMaps.Add(SeaMap);
}
