#include "OriginalNiagaraAuthoringLibrary.h"
#include "Modules/ModuleManager.h"
#include "NiagaraClipboard.h"
#include "NiagaraSystem.h"
#include "NiagaraScript.h"
#include "NiagaraEmitter.h"
#include "NiagaraSpriteRendererProperties.h"
#include "Materials/MaterialInterface.h"
#include "UObject/UnrealType.h"
IMPLEMENT_MODULE(FDefaultModuleImpl,OriginalNiagaraAuthoring)
bool UOriginalNiagaraAuthoringLibrary::SetInputExpression(UObject* TypedInput,const FString& Expression, bool bSpawnInfo) {
    if (!TypedInput) return false;
    auto* Property=FindFProperty<FObjectPropertyBase>(TypedInput->GetClass(),TEXT("ClipboardFunctionInput"));
    if (!Property) return false;
    auto* Original=Cast<UNiagaraClipboardFunctionInput>(Property->GetObjectPropertyValue_InContainer(TypedInput));
    if (!Original) return false;
    auto Type = Original->InputType;
    if (bSpawnInfo) {
        Type = FNiagaraTypeDefinition(FNiagaraSpawnInfo::StaticStruct());
        auto* TypeProperty = FindFProperty<FStructProperty>(TypedInput->GetClass(), TEXT("TypeDefinition"));
        if (!TypeProperty || TypeProperty->Struct != FNiagaraTypeDefinition::StaticStruct()) return false;
        *TypeProperty->ContainerPtrToValuePtr<FNiagaraTypeDefinition>(TypedInput) = Type;
    }
    auto* Input=UNiagaraClipboardFunctionInput::CreateExpressionValue(TypedInput,Original->InputName,Type,TOptional<bool>(),Expression);
    Property->SetObjectPropertyValue_InContainer(TypedInput,const_cast<UNiagaraClipboardFunctionInput*>(Input));
    return true;
}
void UOriginalNiagaraAuthoringLibrary::SetOriginalUserDefaults(UNiagaraSystem* System) {
    auto& Store=System->GetExposedParameters();
    const FNiagaraTypeDefinition Float=FNiagaraTypeDefinition::GetFloatDef();
    for(const TCHAR* Name : {TEXT("User.GridSize"),TEXT("User.WightScale"),TEXT("User.HeightScale")}) {
        FNiagaraVariable V(Float,Name);
        Store.AddParameter(V); Store.SetParameterValue(1.f,V);
    }
    FNiagaraVariable Color(FNiagaraTypeDefinition::GetColorDef(),TEXT("User.ParticleColor"));
    Store.AddParameter(Color); Store.SetParameterValue(FLinearColor(0,2,12,1),Color);
}
bool UOriginalNiagaraAuthoringLibrary::CompileNow(UNiagaraSystem* System) {
    for (const FNiagaraEmitterHandle& Handle : System->GetEmitterHandles()) {
        auto* Emitter = Handle.GetInstance().GetEmitterData();
        Emitter->CalculateBoundsMode = ENiagaraEmitterCalculateBoundMode::Fixed;
        Emitter->FixedBounds = FBox(FVector(-260), FVector(260));
        Emitter->InterpolatedSpawnMode = ENiagaraInterpolatedSpawnMode::Interpolation;
    }
    System->RequestCompile(true); System->WaitForCompilationComplete();
    return System->IsReadyToRun() && System->IsValid();
}
FString UOriginalNiagaraAuthoringLibrary::DescribeEmitter(UNiagaraSystem* System) {
    FString Text;
    for (const FNiagaraEmitterHandle& Handle : System->GetEmitterHandles()) {
        const auto* Emitter=Handle.GetInstance().GetEmitterData();
        Text += FString::Printf(TEXT("%s;CPU=%d;local=%d;fixed=%d;interp=%d;bounds=%s"), *Handle.GetName().ToString(),
            Emitter->SimTarget==ENiagaraSimTarget::CPUSim, bool(Emitter->bLocalSpace),
            Emitter->CalculateBoundsMode==ENiagaraEmitterCalculateBoundMode::Fixed,
            Emitter->InterpolatedSpawnMode==ENiagaraInterpolatedSpawnMode::Interpolation, *Emitter->FixedBounds.ToString());
        for (auto* Renderer : Emitter->GetRenderers()) {
            const auto* Sprite=CastChecked<UNiagaraSpriteRendererProperties>(Renderer);
            Text += FString::Printf(TEXT(";sprite=%s,enabled=%d,custom=%d,facing=%d"), *GetPathNameSafe(Sprite->Material),
                Sprite->GetIsEnabled(), Sprite->Alignment==ENiagaraSpriteAlignment::CustomAlignment, int(Sprite->FacingMode));
        }
    }
    return Text;
}