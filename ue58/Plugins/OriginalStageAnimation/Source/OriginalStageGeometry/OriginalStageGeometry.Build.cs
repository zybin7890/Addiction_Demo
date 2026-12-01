using UnrealBuildTool;
public class OriginalStageGeometry : ModuleRules {
    public OriginalStageGeometry(ReadOnlyTargetRules Target) : base(Target) {
        PCHUsage=PCHUsageMode.UseExplicitOrSharedPCHs;
        PublicDependencyModuleNames.AddRange(new[] {"Core","CoreUObject","Engine"});
        PrivateDependencyModuleNames.AddRange(new[] {"RenderCore","RHI"});
    }
}
