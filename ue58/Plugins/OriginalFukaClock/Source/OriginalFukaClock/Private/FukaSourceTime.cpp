#include "FukaSourceTime.h"
#include "Animation/AnimSequence.h"
#include "Animation/SkeletalMeshActor.h"
#include "Components/SkeletalMeshComponent.h"
#include "Modules/ModuleManager.h"

IMPLEMENT_MODULE(FDefaultModuleImpl,OriginalFukaClock)

void UFukaSourceAnimInstance::NativeInitializeAnimation()
{
    Super::NativeInitializeAnimation();
    USkeletalMeshComponent* Mesh=GetSkelMeshComponent();
    if(Mesh && Mesh->AnimationData.AnimToPlay)
    {
        SetAnimationAsset(Mesh->AnimationData.AnimToPlay,false,0.f);
        SetPlaying(false);
        SetCurrentClipTime(CurrentClipTime);
    }
}

void UFukaSourceAnimInstance::SetCurrentClipTime(float InValue)
{
    CurrentClipTime=InValue;
    SetPosition(CurrentClipTime,false);
}

UFukaSourceMorphClock* UFukaSourceMorphClock::Install(ASkeletalMeshActor* Actor)
{
    if(!Actor) return nullptr;
    if(auto* Existing=Actor->FindComponentByClass<UFukaSourceMorphClock>()) return Existing;
    auto* Component=NewObject<UFukaSourceMorphClock>(Actor,TEXT("MorphHelper"),RF_Transactional);
    Actor->AddInstanceComponent(Component);
    Component->RegisterComponent();
    return Component;
}

void UFukaSourceMorphClock::SetUseSequenceTrackTime(bool bValue)
{
    bUseSequenceTrackTime=bValue;
    if(bValue) SetSequenceTrackTime(SequenceTrackTime);
}

void UFukaSourceMorphClock::SetSequenceTrackTime(float InValue)
{
    SequenceTrackTime=InValue;
    auto* Actor=Cast<ASkeletalMeshActor>(GetOwner());
    if(!Actor || !bUseSequenceTrackTime) return;
    const float Frame=(SequenceTrackTime-OffsetInSeconds)*30.f;
    for(const FFukaMorphCurveBinding& Binding: Bindings)
    {
        if(Binding.Curve)
        {
            const float Weight=FMath::Min(1.f,Binding.Curve->GetFloatValue(Frame));
            Actor->GetSkeletalMeshComponent()->SetMorphTarget(Binding.Target,Weight);
        }
    }
}
#include "Misc/FileHelper.h"
bool UFukaSourceMorphClock::ExportSkinMatrices(const FString& FileName)
{
    ASkeletalMeshActor* Actor=Cast<ASkeletalMeshActor>(GetOwner());
    if(!Actor) return false;
    USkeletalMeshComponent* Mesh=Actor->GetSkeletalMeshComponent();
    Mesh->TickAnimation(0.f,false);
    Mesh->RefreshBoneTransforms();
    TArray<FMatrix44f> Matrices;
    Mesh->CacheRefToLocalMatrices(Matrices);
    return !Matrices.IsEmpty() && FFileHelper::SaveArrayToFile(
        MakeArrayView(reinterpret_cast<const uint8*>(Matrices.GetData()),Matrices.Num()*sizeof(FMatrix44f)),*FileName);
}
