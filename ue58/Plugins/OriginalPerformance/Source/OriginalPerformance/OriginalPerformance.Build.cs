using UnrealBuildTool;
public class OriginalPerformance : ModuleRules
{
    public OriginalPerformance(ReadOnlyTargetRules target) : base(target)
    {
        PublicDependencyModuleNames.AddRange(new[]{"Core","CoreUObject","Engine"});
        PrivateDependencyModuleNames.AddRange(new[]{"LevelSequence","MovieScene","CinematicCamera","InputCore","RHI","RenderCore","Slate","SlateCore","ApplicationCore","OriginalLightControl"});
    }
}
