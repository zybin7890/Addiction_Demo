using UnrealBuildTool;
public class OriginalFukaMesh : ModuleRules {
    public OriginalFukaMesh(ReadOnlyTargetRules Target) : base(Target) {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PublicDependencyModuleNames.AddRange(new[] {"Core","CoreUObject","Engine"});
        if(Target.bBuildEditor) PrivateDependencyModuleNames.AddRange(new[] {"MeshDescription","StaticMeshDescription","SkeletalMeshDescription","RenderCore"});
    }
}
