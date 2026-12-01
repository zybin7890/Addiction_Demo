using UnrealBuildTool;

public class OriginalMaterialCatalog : ModuleRules
{
    public OriginalMaterialCatalog(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine" });
    }
}
