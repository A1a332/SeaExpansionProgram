#pragma once
// ★2026-11-25 肥鱼"共享注册表"：每个 cpp 自己上报常驻 UObject，模块统一 InstallAll/ResetAll。
//   纯 C++ 静态类（不进 UHT，避开 C2143）。实现在 SEPModule.cpp。
//   只 AddRoot mod 生命周期内一直用的对象（MPC 资产这种）；World/Level 里的 actor/component/MID 绝不 root。

#include "UObject/Object.h"

class UMaterialParameterCollection;

class SEPGC
{
public:
    // 谁加载谁上报：把常驻对象登记进注册表（幂等，重复调用无副作用）
    static void Root(UObject* Obj);

    // 撤销登记（换对象/卸载时用；不立即销毁，只解除引用）
    static void Unroot(UObject* Obj);

    // 模块 StartupModule 调：对注册表里所有对象执行 AddToRoot（懒装，避免 DllMain 时机问题）
    static void InstallAll();

    // 模块 ShutdownModule 调：RemoveFromRoot + 清空（必须在 UObject 系统关闭前）
    static void ResetAll();
};
