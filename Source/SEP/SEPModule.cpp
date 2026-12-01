#include "SEPModule.h"
#include "Logging/LogMacros.h"
#include "SEPVersion.h"
#include "SEPNodeResourceDescriptors.h"   // SEPSepBindConveyorItemHook（传送带物品注册钩子）
#include "SEPGC.h"
#include "UObject/UObjectGlobals.h"       // AddToRoot / RemoveFromRoot
#include "ShaderCodeLibrary.h"           // FShaderCodeLibrary::OpenLibrary（SEPWeather 独立 shader 库）
#include "Misc/Paths.h"

DEFINE_LOG_CATEGORY_STATIC(LogSEP, Log, All);

// ============================================================================
// ★2026-11-25 肥鱼"共享注册表"实现（谁加载谁上报，模块统一 InstallAll/ResetAll）
//   TSet<TObjectPtr<>> 弱跟踪；InstallAll 才 AddToRoot（startup 时机，非 DllMain）。
// ============================================================================
namespace SEPGCImpl
{
    static TSet<TObjectPtr<UObject>> Roots;       // 已上报的常驻对象
    static TSet<UObject*> AddedRoots;             // 实际 AddToRoot 过的（ResetAll 要 RemoveFromRoot）
    static bool bInstalled = false;
}

void SEPGC::Root(UObject* Obj)
{
    if (!Obj) return;
    SEPGCImpl::Roots.Add(Obj);
    // 已 InstallAll 阶段动态上报的对象：立刻 AddToRoot（覆盖换图后重新 LoadObject 的新 MPC）
    if (SEPGCImpl::bInstalled && !SEPGCImpl::AddedRoots.Contains(Obj))
    {
        Obj->AddToRoot();
        SEPGCImpl::AddedRoots.Add(Obj);
    }
}

void SEPGC::Unroot(UObject* Obj)
{
    if (!Obj) return;
    if (SEPGCImpl::AddedRoots.Contains(Obj))
    {
        Obj->RemoveFromRoot();
        SEPGCImpl::AddedRoots.Remove(Obj);
    }
    SEPGCImpl::Roots.Remove(Obj);
}

void SEPGC::InstallAll()
{
    SEPGCImpl::bInstalled = true;
    for (UObject* Obj : SEPGCImpl::Roots)
    {
        if (Obj && !SEPGCImpl::AddedRoots.Contains(Obj))
        {
            Obj->AddToRoot();
            SEPGCImpl::AddedRoots.Add(Obj);
            UE_LOG(LogSEP, Log, TEXT("[SEPGC] rooted: %s"), *Obj->GetPathName());
        }
    }
}

void SEPGC::ResetAll()
{
    // ★必须早于 UObject 系统关闭（ShutdownModule 里调），否则 RemoveFromRoot 崩。
    for (UObject* Obj : SEPGCImpl::AddedRoots)
    {
        if (Obj) { Obj->RemoveFromRoot(); }
    }
    SEPGCImpl::AddedRoots.Empty();
    SEPGCImpl::Roots.Empty();
    SEPGCImpl::bInstalled = false;
}

void FSEPModule::StartupModule() {
    // Fingerprint line: confirms which SEP build the game actually loaded.
    UE_LOG(LogSEP, Log, TEXT("SEP (Sea Expansion Program) ") SEP_VERSION_TEXT TEXT(" loaded."));

    // 必须先于传送带链子系统构建物品索引表（BuildItemDescriptorRepArray）：
    // 我们自建的生物质/菌丝体物品类不在 AssetRegistry 里，只能靠这个官方钩子登记。
    SEPSepBindConveyorItemHook();

    // 指令三：强制所有 SEP 自建 native 类 CDO 注册进 UObject 注册表，
    // 原版系统启动时遍历物品才能认到本类。
    SEPSepTouchNativeClasses();

    // ★2026-11-25 肥鱼共享注册表：startup 阶段把各 cpp 上报的常驻对象 AddToRoot
    SEPGC::InstallAll();

    // ★09:10 肥鱼正解：4 个自建 M 材质（星空/天气PPM）的 shader 在独立库 SEPWeather 里。
    //   游戏只自动 open 插件名库(SEP)，不会 open SEPWeather ⇒ 手动 open。
    //   archive 挂在 SEP 插件 Content 目录（同一个 pak），库名 SEPWeather 不与主 SEP 库撞名。
    //   必须在材质 LoadObject(WorldBeginPlay) 之前——StartupModule 最早。
    {
        const FString LibDir = FPaths::Combine(FPaths::ProjectModsDir(), TEXT("SEP/Content/"));
        const bool bOpened = FShaderCodeLibrary::OpenLibrary(TEXT("SEPWeather"), LibDir, true);
        UE_LOG(LogSEP, Warning, TEXT("[SEPShaderLib] OpenLibrary(SEPWeather, %s) = %d"),
            *LibDir, bOpened ? 1 : 0);
    }
}

void FSEPModule::ShutdownModule() {
    // ★2026-11-25 03:44 退出崩 Index>=0（UObjectArray.h:1037）根因：
    //   RemoveFromRoot 在 UnloadModulesAtShutdown 阶段 UObject 数组已部分清理 ⇒ 访问失效索引。
    //   进程退出时 GC 根自动全部释放，AddToRoot 的对象无需手动 RemoveFromRoot ⇒ 不调 ResetAll。
    //   （肥鱼：一个 MPC 才多大、mod 生命周期内常驻没问题；真正需要 Reset 的是热重载，本机无。）
    UE_LOG(LogSEP, Log, TEXT("SEP unloaded."));
}

IMPLEMENT_MODULE(FSEPModule, SEP)

