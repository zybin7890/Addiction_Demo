using UnrealBuildTool;
public class OriginalLightControl : ModuleRules
{
    public OriginalLightControl(ReadOnlyTargetRules Target) : base(Target)
    {
        PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "LevelSequence", "MovieScene", "Json" });
    }
}
