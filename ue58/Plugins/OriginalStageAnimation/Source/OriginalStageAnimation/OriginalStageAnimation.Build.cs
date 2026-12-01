using UnrealBuildTool;
public class OriginalStageAnimation : ModuleRules {
    public OriginalStageAnimation(ReadOnlyTargetRules Target) : base(Target) {
        PCHUsage=PCHUsageMode.UseExplicitOrSharedPCHs;
        PrivateDependencyModuleNames.AddRange(new[] {"Core","CoreUObject","Engine"});
    }
}
