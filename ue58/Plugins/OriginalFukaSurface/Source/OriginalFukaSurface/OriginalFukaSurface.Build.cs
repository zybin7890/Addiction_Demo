using UnrealBuildTool;
using System.IO;
public class OriginalFukaSurface : ModuleRules {
    public OriginalFukaSurface(ReadOnlyTargetRules target):base(target) {
        PrivateDependencyModuleNames.AddRange(new[]{"Core","CoreUObject","Engine","RHI","RenderCore","Renderer","Projects","LevelSequence","MovieScene"});
        PrivateIncludePaths.Add(Path.Combine(EngineDirectory,"Source/Runtime/Renderer/Private"));
        // FPostProcessingInputs (the PrePostProcessPass payload) is declared in Renderer/Internal.
        PrivateIncludePaths.Add(Path.Combine(EngineDirectory,"Source/Runtime/Renderer/Internal"));
    }
}
