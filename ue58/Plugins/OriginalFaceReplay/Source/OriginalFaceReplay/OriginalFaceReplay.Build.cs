using UnrealBuildTool;
public class OriginalFaceReplay : ModuleRules {
    public OriginalFaceReplay(ReadOnlyTargetRules target) : base(target) {
        PCHUsage=PCHUsageMode.UseExplicitOrSharedPCHs;
        PrivateDependencyModuleNames.AddRange(new[]{"Core","CoreUObject","Engine","RHI","RenderCore","D3D12RHI"});
        AddEngineThirdPartyPrivateStaticDependencies(target,"DX12");
        bEnableExceptions=true;
    }
}
