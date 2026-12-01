#pragma once

#include "Module/GameInstanceModule.h"
#include "SEPGameInstanceModule.generated.h"

/**
 * SML auto-discovers this native class as a root game-instance module (bRootModule, set in the
 * constructor) and registers every entry in GameMaps into the "Choose A Map" picker at init.
 * The USMLGameMapData is built in code, so no .uasset authoring is needed for the map metadata;
 * only the referenced .umap world (Content/Maps/SeaLevel.umap) must physically exist.
 */
UCLASS()
class USEPGameInstanceModule : public UGameInstanceModule {
    GENERATED_BODY()
public:
    USEPGameInstanceModule();
};
