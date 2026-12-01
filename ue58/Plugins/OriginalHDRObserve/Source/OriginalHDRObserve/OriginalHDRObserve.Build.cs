using UnrealBuildTool;
public class OriginalHDRObserve : ModuleRules {
 public OriginalHDRObserve(ReadOnlyTargetRules target):base(target) {
    PrivateDependencyModuleNames.AddRange(new[]{"Core","CoreUObject","Engine","RHI","RenderCore","Renderer","LevelSequence","MovieScene","Slate","SlateCore"});
 }
}
