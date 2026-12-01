using UnrealBuildTool;
public class OriginalFukaAnimation : ModuleRules {
    public OriginalFukaAnimation(ReadOnlyTargetRules Target) : base(Target) {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PrivateDependencyModuleNames.AddRange(new[] {"Core","CoreUObject","Engine"});
    }
}
