using UnrealBuildTool;
using System.IO;

public class OriginalPXScene : ModuleRules
{
    public OriginalPXScene(ReadOnlyTargetRules Target) : base(Target)
    {
        PrivateDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "Renderer", "RenderCore", "RHI" });
        PrivateIncludePaths.Add(Path.Combine(GetModuleDirectory("Renderer"), "Private"));
        PrivateIncludePaths.Add(Path.Combine(GetModuleDirectory("Renderer"), "Internal"));
    }
}
