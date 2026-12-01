#if WITH_EDITOR
#include "OriginalLightControlWorld.h"
#include "Components/LightComponent.h"
#include "Engine/Light.h"
#include "Engine/StaticMeshActor.h"
#include "Components/StaticMeshComponent.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Engine/PostProcessVolume.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "LevelSequenceActor.h"
#include "LevelSequencePlayer.h"

void CheckOriginalLightControl(UOriginalLightControlWorld* Sub, ALevelSequenceActor* Main)
{
    static bool Done=false;
    if(Done||!Main||!Main->GetSequencePlayer()->GetSequence())return;
    Done=true;
    UWorld* W=Sub->GetWorld();
    for(float Seconds: {28.30f,34.40f,51.96f,192.30f,193.05f,193.433f,195.3999f,195.4001f,196.4168f,193.05f})
    {
        auto* Player=Main->GetSequencePlayer();
        Player->SetPlaybackPosition(FMovieSceneSequencePlaybackParams(Seconds,EUpdatePositionMethod::Jump));
        const bool Applied=Sub->EvaluateMaster();
        UE_LOG(LogTemp,Display,TEXT("OriginalLightingSample target=%.6f acquired=%.9f applied=%d tick=%d snapshot=%d mode=%d outdoor=%d"),
               Seconds,Player->GetCurrentTime().AsSeconds(),Applied,Sub->GetLastSourceTick(),Sub->GetAppliedSnapshot(),
               Sub->GetLastLightMode(),Sub->GetEffectiveOutdoor());
        for(TActorIterator<AActor> It(W);It;++It)
        {
            const FString L=It->GetLevel()->GetOutermost()->GetName();
            if(It->GetFName()==TEXT("MMD_WhiteLight2_2") || It->GetFName()==TEXT("MMD_WhiteLight_240"))
                if(auto* Mesh=Cast<AStaticMeshActor>(*It))
                {
                    auto* C=Mesh->GetStaticMeshComponent();
                    for(int32 Slot=0;Slot<C->GetNumMaterials();++Slot)
                    {
                        UMaterialInterface* Mat=C->GetMaterial(Slot);FLinearColor Value=FLinearColor::Black;
                        const bool Resolved=Mat && Mat->GetVectorParameterValue(FMaterialParameterInfo(TEXT("LightColor")),Value);
                        UMaterialInterface* Parent=Mat;
                        while(auto* D=Cast<UMaterialInstanceDynamic>(Parent)) Parent=D->Parent.Get();
                        UE_LOG(LogTemp,Display,TEXT("OriginalLightingPanel actor=%s slot=%d material=%s parent=%s resolved=%d parameter=%s"),
                               *It->GetName(),Slot,*GetNameSafe(Mat),*GetPathNameSafe(Parent),int(Resolved),*Value.ToString());
                    }
                }
            if(It->GetFName()==TEXT("PostProcessVolume_2")&&L.EndsWith(TEXT("/Level_MMD")))
                if(auto* Post=Cast<APostProcessVolume>(*It))UE_LOG(LogTemp,Display,TEXT("OriginalLightingPost actor=%s GI=%s override=%d"),*It->GetName(),*Post->Settings.IndirectLightingColor.ToString(),int(Post->Settings.bOverride_IndirectLightingColor));
            if(It->GetFName()==TEXT("CharGroupRoot") || It->GetFName()==TEXT("SKEL_Fuka1012_003_2"))
                UE_LOG(LogTemp,Display,TEXT("OriginalLightingTransform level=%s actor=%s transform=%s"),*L,*It->GetName(),*It->GetActorTransform().ToHumanReadableString().Replace(TEXT("\n"),TEXT(" ")));
            if(It->ActorHasTag(TEXT("MainLight"))||It->ActorHasTag(TEXT("BLightUP"))||It->GetFName()==TEXT("Cha_Light2")||It->GetFName()==TEXT("SpotLight_5"))
                if(auto* Light=Cast<ALight>(*It))
                {
                    auto* C=Light->GetLightComponent();
                    UE_LOG(LogTemp,Display,TEXT("OriginalLightingLamp level=%s actor=%s rgb=%s intensity=%.6f xyz=%s"),*L,*It->GetName(),*C->LightColor.ToHex(),C->Intensity,*It->GetActorLocation().ToString());
                }
        }
    }
    UE_LOG(LogTemp,Display,TEXT("OriginalLightingChecksComplete"));
    FPlatformMisc::RequestExit(false);
}
#endif
