using UnrealBuildTool;

public class SEP : ModuleRules {
    public SEP(ReadOnlyTargetRules Target) : base(Target) {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PrivateDefinitions.Add("_CRT_SECURE_NO_WARNINGS");

        PublicDependencyModuleNames.AddRange(new string[] {
            "Core",
            "CoreUObject",
            "Engine",
            "InputCore",
            "FactoryGame",   // Satisfactory game module
            "SML",           // Satisfactory Mod Loader (UGameInstanceModule, USMLGameMapData)
            "RenderCore",    // FShaderCodeLibrary::OpenLibrary（SEPWeather 独立 shader 库）
        });

        PrivateDependencyModuleNames.AddRange(new string[] {
            "Projects",

            // FSlateBrush（HUB 里程碑卡片图标 mSchematicIcon）需要 Slate/SlateCore。
            // 不加会链接失败：LNK2019 无法解析 FSlateBrush::FSlateBrush(void) /
            // FSlateBrush::SetResourceObject(UObject*)（ ）。
            "Slate",
            "SlateCore",
            // 实时高度显示控件（USEPSepAltitudeWidget）需要 UMG（UUserWidget/UTextBlock）。
            "UMG",
            // 轻量化（合并）地基的识别需要：命中 → FInstanceHandle → 真实建筑类。
            // 不加这个模块就无法解析 AFGLightweightBuildableSubsystem 的实例
            // （ ：平台地基被引擎合并后 hit actor 变成子系统本身，
            // 全息图因此判不是地基→ 位置不更新 → 停在海面上）。
            "AbstractInstance",
        });

        // Chinese source literals: UBT adds /utf-8 unconditionally (VCToolChain.cs), so the
        // NSLOCTEXT strings below are compiled as UTF-8 without extra flags.
    }
}
