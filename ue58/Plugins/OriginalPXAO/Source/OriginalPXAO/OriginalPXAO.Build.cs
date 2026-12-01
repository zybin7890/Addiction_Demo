using UnrealBuildTool;

public class OriginalPXAO : ModuleRules
{
    public OriginalPXAO(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PublicDependencyModuleNames.AddRange(new[] { "Core", "RenderCore", "RHI" });
        PrivateDependencyModuleNames.Add("Projects");
        RuntimeDependencies.Add("$(PluginDir)/Shaders/Bytecode/OriginalSpatialFilter.dxbc", StagedFileType.UFS);
        RuntimeDependencies.Add("$(PluginDir)/Shaders/Bytecode/OriginalShadowIngest.dxbc", StagedFileType.UFS);
    }
}
