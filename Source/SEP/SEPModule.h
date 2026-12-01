#pragma once

#include "Modules/ModuleManager.h"

/** Standard UE plugin module entry point. The actual map registration lives in
 * USEPGameInstanceModule (auto-discovered by SML as a native root module). */
class FSEPModule : public IModuleInterface {
public:
    virtual void StartupModule() override;
    virtual void ShutdownModule() override;
};
