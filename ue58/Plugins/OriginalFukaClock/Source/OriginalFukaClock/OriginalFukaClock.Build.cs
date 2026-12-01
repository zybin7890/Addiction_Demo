using UnrealBuildTool;
public class OriginalFukaClock : ModuleRules
{
    public OriginalFukaClock(ReadOnlyTargetRules target) : base(target)
    {
        PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine" });
    }
}
