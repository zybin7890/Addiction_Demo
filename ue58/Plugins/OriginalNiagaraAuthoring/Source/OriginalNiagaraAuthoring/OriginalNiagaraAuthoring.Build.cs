using UnrealBuildTool;
public class OriginalNiagaraAuthoring : ModuleRules {
    public OriginalNiagaraAuthoring(ReadOnlyTargetRules Target) : base(Target) {
        PrivateDependencyModuleNames.AddRange(new[] {"Core","CoreUObject","Engine","Niagara","NiagaraEditor","NiagaraCore","UnrealEd"});
    }
}
