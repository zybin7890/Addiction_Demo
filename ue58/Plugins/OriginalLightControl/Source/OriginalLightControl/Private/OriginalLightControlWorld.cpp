#include "OriginalLightControlWorld.h"
#include "Components/LightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Light.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "LevelSequence.h"
#include "LevelSequenceActor.h"
#include "LevelSequencePlayer.h"
#include "Modules/ModuleManager.h"
#include "Misc/CommandLine.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimSequence.h"
#include "Animation/Skeleton.h"
#include "Dom/JsonObject.h"
#include "Materials/MaterialInterface.h"
#include "Misc/FileHelper.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "Animation/SkeletalMeshActor.h"
#include "Camera/CameraComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PoseableMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Channels/MovieSceneFloatChannel.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/SpotLightComponent.h"
#include "Engine/ExponentialHeightFog.h"
#include "Materials/MaterialParameterCollection.h"
#include "Materials/MaterialParameterCollectionInstance.h"

IMPLEMENT_MODULE(FDefaultModuleImpl,OriginalLightControl)
namespace
{
struct Key { int32 Time, Value; };
struct SnapshotLight { FVector Position; FRotator Rotation; FColor Color; float Intensity; };
struct Snap { FVector Position; FRotator Rotation; SnapshotLight Lamps[2]; };
#include "LightSource.inl"

template<int N>
int32 Sample(const Key (&Keys)[N],int32 Tick,int32 Default)
{
    // UE step channels clamp to the first key before it. Default is used by empty channels.
    int32 Value=N ? Keys[0].Value : Default;
    for (const Key& K:Keys) { if(K.Time>Tick) break; Value=K.Value; }
    return Value;
}
bool IsSourceLevel(const AActor* Actor,const TCHAR* Expected)
{
    if(!Actor||!Actor->GetLevel())return false;
    const FString Package=Actor->GetLevel()->GetOutermost()->GetName();
    return Package.EndsWith(Expected);
}
template<class T>
T* SourceActor(UWorld* W,FName Name,const TCHAR* Level)
{
    for(TActorIterator<T> It(W);It;++It)
        if(It->GetFName()==Name && IsSourceLevel(*It,Level))return *It;
    return nullptr;
}
void SetTagged(UWorld* W,FName Tag,const FLinearColor& Color)
{
    TArray<AActor*> Actors;UGameplayStatics::GetAllActorsWithTag(W,Tag,Actors);
    for(AActor* Actor:Actors)
        if(ALight* Light=Cast<ALight>(Actor)) Light->GetLightComponent()->SetLightColor(Color,true);
}
void SetMesh(AStaticMeshActor* Actor,const FVector& Color,bool IsMain)
{
    if(!Actor)return;
    // These are the original level MID parent assets, in slot order. A mesh slot can
    // retain its static-mesh fallback when its actual level override is unavailable.
    // In that case writing the fallback would give it an unfounded appearance.
    static const FName MainParents[]={TEXT("MI_LightUP"),TEXT("WorldGridMaterial"),TEXT("WorldGridMaterial"),TEXT("WorldGridMaterial"),TEXT("WorldGridMaterial")};
    static const FName TopParents[]={TEXT("M_BLightUP"),TEXT("M_BLightFloor")};
    const TArrayView<const FName> Expected=IsMain ? MakeArrayView(MainParents) : MakeArrayView(TopParents);
    auto* Comp=Actor->GetStaticMeshComponent();
    for(int32 Slot=0;Slot<Expected.Num() && Slot<Comp->GetNumMaterials();++Slot)
    {
        auto* Mat=Comp->GetMaterial(Slot);
        auto* Dynamic=Cast<UMaterialInstanceDynamic>(Mat);
        UMaterialInterface* Parent=Dynamic ? Dynamic->Parent.Get() : Mat;
        while(auto* Nested=Cast<UMaterialInstanceDynamic>(Parent))Parent=Nested->Parent.Get();
        if(!Parent || Parent->GetFName()!=Expected[Slot]) continue;
        if(Expected[Slot]==TEXT("WorldGridMaterial") && Parent->GetOutermost()->GetName()!=TEXT("/Engine/EngineMaterials/WorldGridMaterial")) continue;
        if(!Dynamic)Dynamic=Comp->CreateDynamicMaterialInstance(Slot,Parent);
        if(Dynamic)Dynamic->SetVectorParameterValue(TEXT("LightColor"),FLinearColor(Color));
    }
}
// Diagnostic only, enabled by -OriginalCharXformLog=<seconds>. The character transform in this
// port comes from the sequence player plus the snapshot teleport below; the report separates the
// write, the post-animation state and the pre-render state so a mismatch is measured, not guessed.
double CharXformTarget()
{
    static bool bRead=false;
    static double Target=-1.0;
    if(!bRead)
    {
        bRead=true;
        FString Arg;
        if(FParse::Value(FCommandLine::Get(),TEXT("OriginalCharXformLog="),Arg,false)) Target=FCString::Atod(*Arg);
    }
    return Target;
}
bool CharXformWanted(double Seconds)
{
    const double Target=CharXformTarget();
    return Target>=0.0 && Seconds>=Target;
}
int32 CharXformMoment1=0;
int32 CharXformMoment3=0;
FString JoinedTransform(const FTransform& Transform)
{
    return Transform.ToHumanReadableString().Replace(TEXT("\r"),TEXT(" ")).Replace(TEXT("\n"),TEXT(" "));
}
void ReportFukaActors(UWorld* W,const TCHAR* Moment,ULevelSequencePlayer* Player)
{
    for(TActorIterator<ALevelSequenceActor> It(W);It;++It)
        if(It->GetSequence() && It->GetSequence()->GetFName()==TEXT("LS_FukaSourceTime") && It->GetSequencePlayer())
            UE_LOG(LogTemp,Display,TEXT("CharXform %s characterSequence %.9f"),Moment,It->GetSequencePlayer()->GetCurrentTime().AsSeconds());
    for(TActorIterator<ASkeletalMeshActor> It(W);It;++It)
    {
        ASkeletalMeshActor* Actor=*It;
        if(!Actor->GetName().Contains(TEXT("Fuka1012"))) continue;
        FString Parent=TEXT("none");
        if(const AActor* Attach=Actor->GetAttachParentActor()) Parent=Attach->GetName();
        UE_LOG(LogTemp,Display,TEXT("CharXform %s actor %s parent %s world %s"),Moment,*Actor->GetName(),*Parent,*JoinedTransform(Actor->GetActorTransform()));
        USkeletalMeshComponent* Mesh=Actor->GetSkeletalMeshComponent();
        if(!Mesh)
        {
            UE_LOG(LogTemp,Display,TEXT("CharXform %s actor %s mesh none"),Moment,*Actor->GetName());
            continue;
        }
        UE_LOG(LogTemp,Display,TEXT("CharXform %s actor %s mesh %s compWorld %s relative %s scale %s asset %s"),Moment,*Actor->GetName(),*Mesh->GetName(),
            *JoinedTransform(Mesh->GetComponentTransform()),*JoinedTransform(Mesh->GetRelativeTransform()),*Mesh->GetComponentScale().ToString(),
            Mesh->GetSkeletalMeshAsset() ? *Mesh->GetSkeletalMeshAsset()->GetName() : TEXT("none"));
        if(Mesh->GetNumBones()>0)
            UE_LOG(LogTemp,Display,TEXT("CharXform %s actor %s bone0 %s world %s"),Moment,*Actor->GetName(),*Mesh->GetBoneName(0).ToString(),*JoinedTransform(Mesh->GetBoneTransform(0)));
        const int32 RootBone=Mesh->GetBoneIndex(TEXT("root"));
        if(RootBone!=INDEX_NONE)
            UE_LOG(LogTemp,Display,TEXT("CharXform %s actor %s bone root index %d world %s"),Moment,*Actor->GetName(),RootBone,*JoinedTransform(Mesh->GetBoneTransform(RootBone)));
        UAnimSingleNodeInstance* Node=Mesh->GetSingleNodeInstance();
        if(Node)
        {
            UE_LOG(LogTemp,Display,TEXT("CharXform %s actor %s anim singlenode asset %s time %.6f rate %.6f playing %d"),Moment,*Actor->GetName(),
                Node->GetAnimationAsset() ? *Node->GetAnimationAsset()->GetName() : TEXT("none"),Node->GetCurrentTime(),Node->GetPlayRate(),Node->IsPlaying() ? 1 : 0);
        }
        else if(Mesh->AnimScriptInstance)
        {
            UE_LOG(LogTemp,Display,TEXT("CharXform %s actor %s anim instance %s"),Moment,*Actor->GetName(),*Mesh->AnimScriptInstance->GetClass()->GetName());
        }
        if(Mesh->AnimScriptInstance)
            UE_LOG(LogTemp,Display,TEXT("CharXform %s actor %s rootmotion mode %d"),Moment,*Actor->GetName(),int32(Mesh->AnimScriptInstance->RootMotionMode.GetValue()));
        if(Player)
            if(UCameraComponent* Camera=Player->GetActiveCameraComponent())
            {
                UE_LOG(LogTemp,Display,TEXT("CharXform %s actor %s camera %s class %s loc %s distance %.4f"),Moment,*Actor->GetName(),
                    *Camera->GetOwner()->GetName(),*Camera->GetClass()->GetName(),*Camera->GetComponentLocation().ToString(),
                    (Camera->GetComponentLocation()-Actor->GetActorLocation()).Size());
            }
    }
}
// Deterministic capture frame: -OriginalExactTime=<seconds> jumps the master sequence to exactly
// that time and pauses it, so runs at different frame rates produce the same image and the same
// scene depth (the offscreen step at 640x360 is ~0.39 s, which otherwise lands on an arbitrary frame).
double ExactTimeTarget()
{
    static const double Target=[](){
        FString Text;
        if(!FParse::Value(FCommandLine::Get(),TEXT("OriginalExactTime="),Text)) return -1.0;
        return FCString::Atod(*Text);
    }();
    return Target;
}
FString ToneSlotMapPath()
{
    static const FString Path=[](){
        FString Arg;
        if(FParse::Value(FCommandLine::Get(),TEXT("OriginalToneSlots="),Arg,false) && !Arg.IsEmpty())
            return FPaths::ConvertRelativePathToFull(Arg);
        return FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()/TEXT("Renderer/FukaForward/tone-slot-map.json"));
    }();
    return Path;
}
FString MaterialLabel(const UMaterialInterface* Material)
{
    return Material ? Material->GetPathName() : FString(TEXT("none"));
}
// Slot table: {"0": {"slot_name": "Fuka_Hair1", "source_mi": "MI_Fuka_Hair1",
// "mic_path": "/Game/OriginalPort/.../M_ToneHairUnlit_R"}, ...}. A bare string value is accepted as the
// material path as well, so a partial table can be written by hand.
bool LoadToneSlotMap(TMap<int32,FString>& Out,FString& OutProblem)
{
    const FString Path=ToneSlotMapPath();
    FString Text;
    if(!FFileHelper::LoadFileToString(Text,*Path)) {OutProblem=FString::Printf(TEXT("file missing %s"),*Path);return false;}
    TSharedPtr<FJsonObject> Root;
    const TSharedRef<TJsonReader<>> Reader=TJsonReaderFactory<>::Create(Text);
    if(!FJsonSerializer::Deserialize(Reader,Root) || !Root.IsValid()) {OutProblem=FString::Printf(TEXT("not valid json %s"),*Path);return false;}
    for(const TPair<FString,TSharedPtr<FJsonValue>>& Pair:Root->Values)
    {
        if(!Pair.Value.IsValid()) continue;
        const int32 Slot=FCString::Atoi(*Pair.Key);
        FString Value;
        if(Pair.Value->Type==EJson::String) Value=Pair.Value->AsString();
        else if(Pair.Value->Type==EJson::Object)
        {
            const TSharedPtr<FJsonObject> Entry=Pair.Value->AsObject();
            static const TCHAR* Keys[]={TEXT("mic_path"),TEXT("material"),TEXT("mic"),TEXT("path")};
            for(const TCHAR* Key:Keys) if(Entry->TryGetStringField(Key,Value) && !Value.IsEmpty()) break;
        }
        if(!Value.IsEmpty()) Out.Add(Slot,Value);
    }
    if(Out.Num()==0) {OutProblem=FString::Printf(TEXT("no slot entries in %s"),*Path);return false;}
    return true;
}

float EvalFukaChannel(const FMovieSceneFloatChannel& Channel,int32 Tick)
{
    float Out=0.f;
    Channel.Evaluate(FFrameTime(FFrameNumber(Tick)),Out);
    return Out;
}

float EvalFukaClothFX(int32 Tick)
{
    static const FMovieSceneFloatChannel Channel=[]{
        FMovieSceneFloatChannel C;
        C.SetTickResolution(FFrameRate(24000,1));
        C.PreInfinityExtrap=C.PostInfinityExtrap=RCCE_Constant;
        C.SetDefault(0.f);
        TArray<FFrameNumber> Times={FFrameNumber(-4248),FFrameNumber(3978000),FFrameNumber(4007600)};
        TArray<FMovieSceneFloatValue> Values;
        Values.Emplace_GetRef(1.1f).InterpMode=RCIM_Linear;
        auto& K1=Values.Emplace_GetRef(1.1f);K1.InterpMode=RCIM_Linear;K1.Tangent.LeaveTangent=-3.7162165e-5f;
        Values.Emplace_GetRef(0.013f).InterpMode=RCIM_Cubic;
        C.Set(MoveTemp(Times),MoveTemp(Values));
        return C;
    }();
    return EvalFukaChannel(Channel,Tick);
}

float EvalFukaVisorFX(int32 Tick)
{
    static const FMovieSceneFloatChannel Channel=[]{
        FMovieSceneFloatChannel C;
        C.SetTickResolution(FFrameRate(24000,1));
        C.PreInfinityExtrap=C.PostInfinityExtrap=RCCE_Constant;
        C.SetDefault(1.999f);
        TArray<FFrameNumber> Times={FFrameNumber(-4248),FFrameNumber(3978000),FFrameNumber(4007600)};
        TArray<FMovieSceneFloatValue> Values;
        Values.Emplace_GetRef(0.f).InterpMode=RCIM_Linear;
        auto& K1=Values.Emplace_GetRef(0.f);K1.InterpMode=RCIM_Linear;K1.Tangent.LeaveTangent=6.753378e-5f;
        auto& K2=Values.Emplace_GetRef(1.999f);K2.InterpMode=RCIM_Linear;K2.Tangent.ArriveTangent=6.753378e-5f;
        C.Set(MoveTemp(Times),MoveTemp(Values));
        return C;
    }();
    return EvalFukaChannel(Channel,Tick);
}

float EvalFukaWeaponFX(int32 Tick)
{
    static const FMovieSceneFloatChannel Channel=[]{
        FMovieSceneFloatChannel C;
        C.SetTickResolution(FFrameRate(24000,1));
        C.PreInfinityExtrap=C.PostInfinityExtrap=RCCE_Constant;
        C.SetDefault(0.f);
        TArray<FFrameNumber> Times={FFrameNumber(0),FFrameNumber(3982248),FFrameNumber(4011848)};
        TArray<FMovieSceneFloatValue> Values;
        Values.Emplace_GetRef(0.f).InterpMode=RCIM_Linear;
        auto& K1=Values.Emplace_GetRef(0.f);K1.InterpMode=RCIM_Linear;K1.Tangent.LeaveTangent=6.753378e-5f;
        auto& K2=Values.Emplace_GetRef(1.999f);K2.InterpMode=RCIM_Linear;K2.Tangent.ArriveTangent=6.753378e-5f;
        C.Set(MoveTemp(Times),MoveTemp(Values));
        return C;
    }();
    return EvalFukaChannel(Channel,Tick);
}

void ApplyFukaSlotParameters(UWorld* W,int32 Tick)
{
    if(!W || FParse::Param(FCommandLine::Get(),TEXT("OriginalHideFuka"))) return;
    const float ClothFX=EvalFukaClothFX(Tick);
    const float VisorFX=EvalFukaVisorFX(Tick);
    const float WeaponFX=EvalFukaWeaponFX(Tick);
    static const int32 AnimatedSlots[]={0,1,4,5,6,7,10};
    for(TActorIterator<ASkeletalMeshActor> It(W);It;++It)
    {
        ASkeletalMeshActor* Actor=*It;
        if(!Actor || !Actor->GetName().Contains(TEXT("Fuka1012"))) continue;
        USkeletalMeshComponent* Mesh=Actor->GetSkeletalMeshComponent();
        if(!Mesh) continue;
        const int32 NumMats=Mesh->GetNumMaterials();
        for(int32 Slot:AnimatedSlots)
        {
            if(Slot<0 || Slot>=NumMats) continue;
            UMaterialInterface* Mat=Mesh->GetMaterial(Slot);
            UMaterialInstanceDynamic* MID=Cast<UMaterialInstanceDynamic>(Mat);
            if(!MID && Mat) MID=Mesh->CreateAndSetMaterialInstanceDynamic(Slot);
            if(!MID) continue;
            if(Slot==5 || Slot==6 || Slot==7 || Slot==10)
                MID->SetScalarParameterValue(TEXT("FXIntensity"),ClothFX);
            else if(Slot==4)
                MID->SetScalarParameterValue(TEXT("FX_Intensity"),VisorFX);
            else
                MID->SetScalarParameterValue(TEXT("FX_Intensity"),WeaponFX);
        }
    }
}
}
void UOriginalLightControlWorld::EnsureStageRuntimeOverrides(UWorld* W)
{
    if(bStageRuntimeApplied || !W || !W->IsGameWorld()) return;
    bStageRuntimeApplied = true;
    RT_OutC1 = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/OriginalPort/Stage/RuntimeMaterials/M_RT_MMD_Out_C_1.M_RT_MMD_Out_C_1"));
    RT_OutC2 = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/OriginalPort/Stage/RuntimeMaterials/M_RT_MMD_Out_C_2.M_RT_MMD_Out_C_2"));
    RT_OutNami = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/OriginalPort/Stage/RuntimeMaterials/M_RT_MMD_NAMI.M_RT_MMD_NAMI"));
    RT_WarringLine = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/OriginalPort/Stage/RuntimeMaterials/M_RT_WarringLine.M_RT_WarringLine"));
    RT_SphereFX = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/OriginalPort/Stage/RuntimeMaterials/M_RT_SphereFX.M_RT_SphereFX"));
    RT_OutGlass = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/OriginalPort/Stage/RuntimeMaterials/M_RT_OutGlass.M_RT_OutGlass"));
    RT_OutGlass2 = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/OriginalPort/Stage/RuntimeMaterials/M_RT_OutGlass2.M_RT_OutGlass2"));
    RT_BLightOutdoor = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/OriginalPort/Stage/RuntimeMaterials/M_RT_BLightFloor_Outdoor.M_RT_BLightFloor_Outdoor"));
    RT_CoreBevelOutdoor = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/OriginalPort/Stage/RuntimeMaterials/M_RT_CoreBevel_Outdoor.M_RT_CoreBevel_Outdoor"));
    RT_CabinGlowIndoor = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/OriginalPort/Stage/RuntimeMaterials/M_RT_CabinGlow_Indoor.M_RT_CabinGlow_Indoor"));
    RT_CenterSphere = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/OriginalPort/Stage/RuntimeMaterials/M_RT_CenterSphere.M_RT_CenterSphere"));
    RT_CenterFloor = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/OriginalPort/Stage/RuntimeMaterials/M_RT_CenterFloor.M_RT_CenterFloor"));
    RT_PadMetalOutdoor = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/OriginalPort/Stage/RuntimeMaterials/M_RT_OutPadMetal_Outdoor.M_RT_OutPadMetal_Outdoor"));
    RT_BlisterEmber = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/OriginalPort/Stage/RuntimeMaterials/M_RT_BlisterEmber.M_RT_BlisterEmber"));

    auto SaveSlots = [](UMeshComponent* Comp, TArray<TObjectPtr<UMaterialInterface>>& Out) {
        Out.Reset();
        if(!Comp) return;
        for(int32 i = 0; i < Comp->GetNumMaterials(); ++i) Out.Add(Comp->GetMaterial(i));
    };

    if(AStaticMeshActor* C56 = SourceActor<AStaticMeshActor>(W, TEXT("SM_MMD_Out_C_56"), TEXT("Level_MMD")))
    {
        if(UStaticMeshComponent* Comp = C56->GetStaticMeshComponent())
        {
            SaveSlots(Comp, SavedOutC56Mats);
            if(RT_OutC1 && Comp->GetNumMaterials() > 6) Comp->SetMaterial(6, RT_OutC1);
            if(RT_OutC2 && Comp->GetNumMaterials() > 7) Comp->SetMaterial(7, RT_OutC2);
            if(RT_OutNami && Comp->GetNumMaterials() > 8) Comp->SetMaterial(8, RT_OutNami);
        }
    }
    if(AStaticMeshActor* C2 = SourceActor<AStaticMeshActor>(W, TEXT("SM_MMD_Out_C_2"), TEXT("Level_MMD")))
    {
        if(UStaticMeshComponent* Comp = C2->GetStaticMeshComponent())
        {
            SaveSlots(Comp, SavedOutC2Mats);
            if(RT_WarringLine && Comp->GetNumMaterials() > 0) Comp->SetMaterial(0, RT_WarringLine);
        }
    }
    if(AStaticMeshActor* Glass = SourceActor<AStaticMeshActor>(W, TEXT("SM_MMD_Out_Glass_53"), TEXT("Level_MMD")))
    {
        if(UStaticMeshComponent* Comp = Glass->GetStaticMeshComponent())
        {
            if(RT_OutGlass && Comp->GetNumMaterials() > 0) Comp->SetMaterial(0, RT_OutGlass);
            if(RT_OutGlass2 && Comp->GetNumMaterials() > 1) Comp->SetMaterial(1, RT_OutGlass2);
        }
    }
    if(AStaticMeshActor* Sph = SourceActor<AStaticMeshActor>(W, TEXT("SM_MMD_Out_2VC_5"), TEXT("Level_MMD")))
    {
        if(UStaticMeshComponent* Comp = Sph->GetStaticMeshComponent())
        {
            if(RT_SphereFX && Comp->GetNumMaterials() > 0) Comp->SetMaterial(0, RT_SphereFX);
        }
    }
    if(AStaticMeshActor* M41 = SourceActor<AStaticMeshActor>(W, TEXT("SM_MMD_Out_M_41"), TEXT("Level_MMD")))
    {
        if(UStaticMeshComponent* Comp = M41->GetStaticMeshComponent())
            SaveSlots(Comp, SavedOutM41Mats);
    }

    // Soften indoor sleep-capsule vent glow (M_BLightFloor -> RT_CabinGlowIndoor) without touching saved umap.
    if(RT_CabinGlowIndoor)
    {
        for(TActorIterator<ASkeletalMeshActor> It(W); It; ++It)
        {
            ASkeletalMeshActor* Cabin = *It;
            if(!Cabin || !IsSourceLevel(Cabin, TEXT("Level_MMD")) || !Cabin->GetName().Contains(TEXT("Cabin"))) continue;
            if(USkeletalMeshComponent* Comp = Cabin->GetSkeletalMeshComponent())
            {
                for(int32 i = 0; i < Comp->GetNumMaterials(); ++i)
                    if(UMaterialInterface* Mat = Comp->GetMaterial(i))
                        if(Mat->GetName().StartsWith(TEXT("M_BLight")))
                            Comp->SetMaterial(i, RT_CabinGlowIndoor);
            }
        }
    }

    // Collect all outdoor static mesh slots that should swap between indoor and outdoor states.
    DynamicSwapComps.Reset();
    DynamicSwapSlots.Reset();
    DynamicSwapOrigMats.Reset();
    DynamicSwapOutdoorMats.Reset();
    for(TActorIterator<AStaticMeshActor> It(W); It; ++It)
    {
        AStaticMeshActor* Actor = *It;
        if(!Actor || !IsSourceLevel(Actor, TEXT("Level_MMD"))) continue;
        const FString AName = Actor->GetName();
        if(!AName.Contains(TEXT("MMD_Out"))) continue;
        if(AName == TEXT("SM_MMD_Out_C_2") || AName == TEXT("SM_MMD_Out_Glass_53") || AName == TEXT("SM_MMD_Out_2VC_5")) continue;
        if(UStaticMeshComponent* Comp = Actor->GetStaticMeshComponent())
        {
            for(int32 s = 0; s < Comp->GetNumMaterials(); ++s)
            {
                if(AName == TEXT("SM_MMD_Out_C_56") && (s == 6 || s == 7 || s == 8)) continue;
                UMaterialInterface* Mat = Comp->GetMaterial(s);
                if(!Mat) continue;
                const FString MName = Mat->GetName();
                UMaterialInterface* Target = nullptr;
                if(MName == TEXT("MI_Sphere"))
                    Target = RT_CenterSphere.Get();
                else if(MName == TEXT("M_Center"))
                    Target = RT_CenterFloor.Get();
                else if(MName.StartsWith(TEXT("M_BLight")) || MName.StartsWith(TEXT("M_ArmLight")) || MName.StartsWith(TEXT("M_Light_Inst")) || MName == TEXT("M_MMD_Out_C_4"))
                    Target = RT_BLightOutdoor.Get();
                else if(MName.StartsWith(TEXT("M_OutBlue")) || MName.StartsWith(TEXT("M_OutGrayMental")) || MName.StartsWith(TEXT("M_OutBlackMental")) || MName.StartsWith(TEXT("M_OutWhiteLogo")) || MName.StartsWith(TEXT("M_WhiteLogo")) || MName == TEXT("M_MMD_Out_C_3") || MName.StartsWith(TEXT("M_OutGreen")) || MName.StartsWith(TEXT("M_Outyellow")))
                    Target = RT_PadMetalOutdoor.Get();
                if(Target)
                {
                    DynamicSwapComps.Add(Comp);
                    DynamicSwapSlots.Add(s);
                    DynamicSwapOrigMats.Add(Mat);
                    DynamicSwapOutdoorMats.Add(Target);
                }
            }
        }
    }

    OutdoorTonedLights.Reset();
    OutdoorLightOrigIntensity.Reset();
    OutdoorLightOrigColor.Reset();
    for(TActorIterator<ALight> It(W); It; ++It)
    {
        ALight* Light = *It;
        if(!Light || !IsSourceLevel(Light, TEXT("Level_MMD"))) continue;
        const FString LName = Light->GetName();
        if(LName.StartsWith(TEXT("OutDoorLight")) || LName.StartsWith(TEXT("OutDoorDoorlight")) || LName.StartsWith(TEXT("outdoorwindowLight")) || LName.StartsWith(TEXT("outdoor_volLight")) || LName.StartsWith(TEXT("OutdooorWarmLight")) || LName == TEXT("OutDoorMainLightRTXON"))
        {
            if(ULightComponent* LC = Light->GetLightComponent())
            {
                OutdoorTonedLights.Add(LC);
                OutdoorLightOrigIntensity.Add(LC->Intensity);
                OutdoorLightOrigColor.Add(LC->GetLightColor());
            }
        }
    }

    if(ASkeletalMeshActor* CoreActor = SourceActor<ASkeletalMeshActor>(W, TEXT("AF_Core_Anim_20"), TEXT("Level_MMD")))
    {
        if(USkeletalMeshComponent* SrcComp = CoreActor->GetSkeletalMeshComponent())
        {
            if(SrcComp->GetSkeletalMeshAsset())
            {
                SaveSlots(SrcComp, SavedCoreMats);
                SrcComp->SetVisibility(false, false);
                SrcComp->SetHiddenInGame(true);
                CorePoseMesh = NewObject<UPoseableMeshComponent>(CoreActor, TEXT("RuntimeCorePoseMesh"));
                CorePoseMesh->SetSkinnedAssetAndUpdate(SrcComp->GetSkeletalMeshAsset());
                CorePoseMesh->SetupAttachment(CoreActor->GetRootComponent());
                CorePoseMesh->SetRelativeTransform(FTransform::Identity);
                CorePoseMesh->RegisterComponent();
                CorePoseMesh->SetBoundsScale(10.f);
                CorePoseMesh->SetCastShadow(true);
                CorePoseMesh->SetVisibility(true);
                CorePoseMesh->SetHiddenInGame(false);
                for(int32 i = 0; i < SavedCoreMats.Num(); ++i)
                    if(SavedCoreMats[i]) CorePoseMesh->SetMaterial(i, SavedCoreMats[i]);
                CoreAnimSeq = LoadObject<UAnimSequence>(nullptr, TEXT("/Game/OriginalPort/Stage/Level_MMD/Rigs/AF_Core_Anim.AF_Core_Anim"));
                UE_LOG(LogTemp, Display, TEXT("StageRuntimeV8 CorePoseMesh initialized bones=%d anim=%d"),
                    SrcComp->GetSkeletalMeshAsset()->GetRefSkeleton().GetNum(), CoreAnimSeq != nullptr);
            }
        }
    }

    if(UStaticMesh* PlaneMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane")))
    {
        if(RT_BlisterEmber)
        {
            AActor* Host = SourceActor<ASkeletalMeshActor>(W, TEXT("AF_Core_Anim_20"), TEXT("Level_MMD"));
            if(!Host) Host = SourceActor<AStaticMeshActor>(W, TEXT("SM_MMD_Out_2VC_5"), TEXT("Level_MMD"));
            if(Host && Host->GetRootComponent())
            {
                EmberInstances = NewObject<UInstancedStaticMeshComponent>(Host, TEXT("RuntimeBlisterEmbers"));
                EmberInstances->SetStaticMesh(PlaneMesh);
                EmberInstances->SetMaterial(0, RT_BlisterEmber);
                EmberInstances->SetCastShadow(false);
                EmberInstances->SetCollisionEnabled(ECollisionEnabled::NoCollision);
                EmberInstances->SetBoundsScale(20.f);
                EmberInstances->SetupAttachment(Host->GetRootComponent());
                EmberInstances->SetAbsolute(true, true, true);
                EmberInstances->RegisterComponent();
                EmberInstances->SetVisibility(false);
            }
        }
    }
}
void UOriginalLightControlWorld::UpdateStageRuntimeState(UWorld* W, double Seconds, bool bOutdoor)
{
    if(!W || !W->IsGameWorld()) return;

    // HoloBound & Out_Core1 are only active during Key_BoundTime bursts [2210399..2598400] & [5434000..5686000].
    const int32 HoloTick = int32(FMath::FloorToDouble(Seconds * 24000.0));
    const bool bShowHoloBound = !bOutdoor && ((HoloTick >= 2210399 && HoloTick <= 2598400) || (HoloTick >= 5434000 && HoloTick <= 5686000));
    const int32 DesiredHoloState = bShowHoloBound ? 1 : 0;
    if(DesiredHoloState != LastHoloBoundState)
    {
        LastHoloBoundState = DesiredHoloState;
        if(AActor* Holo = SourceActor<AActor>(W, TEXT("BP_HoloTerrain_Sequencer_4"), TEXT("Level_MMD")))
        {
            TArray<UStaticMeshComponent*> Comps;
            Holo->GetComponents(Comps);
            for(UStaticMeshComponent* C : Comps)
                if(C && (C->GetName().Contains(TEXT("HoloBound")) || C->GetName().Contains(TEXT("Out_Core1"))))
                {
                    C->SetVisibility(bShowHoloBound);
                    C->SetHiddenInGame(!bShowHoloBound);
                }
        }
    }

    const int32 DesiredState = bOutdoor ? 1 : 0;
    if(DesiredState != LastOutdoorMeshState)
    {
        LastOutdoorMeshState = DesiredState;
        if(AActor* Sky = SourceActor<AActor>(W, TEXT("SkyLight_1"), TEXT("Level_MMD")))
            Sky->SetActorHiddenInGame(bOutdoor);

        if(AExponentialHeightFog* FogActor = SourceActor<AExponentialHeightFog>(W, TEXT("ExponentialHeightFog_1"), TEXT("Level_MMD")))
        {
            if(UExponentialHeightFogComponent* Fog = FogActor->GetComponent())
            {
                if(bOutdoor)
                {
                    Fog->SetFogInscatteringColor(FLinearColor(0.29f, 0.118f, 0.088f, 1.0f));
                    Fog->SetFogDensity(0.0092f);
                    Fog->SetFogMaxOpacity(0.54f);
                }
                else
                {
                    Fog->SetFogInscatteringColor(FLinearColor(0.048f, 0.048f, 0.056f, 1.0f));
                    Fog->SetFogDensity(0.0032f);
                    Fog->SetFogMaxOpacity(0.16f);
                }
            }
        }

        for(int32 i = 0; i < DynamicSwapComps.Num(); ++i)
        {
            if(UMeshComponent* Comp = DynamicSwapComps[i].Get())
            {
                UMaterialInterface* Target = bOutdoor ? DynamicSwapOutdoorMats[i].Get() : DynamicSwapOrigMats[i].Get();
                if(Target && DynamicSwapSlots[i] < Comp->GetNumMaterials())
                    Comp->SetMaterial(DynamicSwapSlots[i], Target);
            }
        }

        const float SdrOutdoorScale = 1.0f;
        for(int32 i = 0; i < OutdoorTonedLights.Num(); ++i)
        {
            if(ULightComponent* LC = OutdoorTonedLights[i].Get())
            {
                if(bOutdoor)
                {
                    const FString LName = LC->GetOwner() ? LC->GetOwner()->GetName() : FString();
                    if(LName.StartsWith(TEXT("outdoorwindowLight")))
                    {
                        LC->SetIntensity(OutdoorLightOrigIntensity[i] * 0.64f * SdrOutdoorScale);
                        LC->SetLightColor(FLinearColor(1.0f, 0.32f, 0.145f, 1.0f), true);
                    }
                    else if(LName.StartsWith(TEXT("OutDoorDoorlight")))
                    {
                        LC->SetIntensity(OutdoorLightOrigIntensity[i] * 0.66f * SdrOutdoorScale);
                        LC->SetLightColor(FLinearColor(1.0f, 0.32f, 0.145f, 1.0f), true);
                    }
                    else if(LName.StartsWith(TEXT("OutdooorWarmLight")))
                    {
                        LC->SetIntensity(OutdoorLightOrigIntensity[i] * 0.76f * SdrOutdoorScale);
                        LC->SetLightColor(FLinearColor(1.0f, 0.32f, 0.145f, 1.0f), true);
                    }
                    else if(LName == TEXT("OutDoorMainLightRTXON"))
                    {
                        LC->SetIntensity(OutdoorLightOrigIntensity[i] * 0.95f * SdrOutdoorScale);
                        LC->SetLightColor(FLinearColor(1.0f, 0.31f, 0.135f, 1.0f), true);
                    }
                    else
                    {
                        LC->SetIntensity(OutdoorLightOrigIntensity[i] * 0.84f * SdrOutdoorScale);
                        LC->SetLightColor(FLinearColor(0.98f, 0.32f, 0.145f, 1.0f), true);
                    }
                }
                else
                {
                    LC->SetIntensity(OutdoorLightOrigIntensity[i]);
                    LC->SetLightColor(OutdoorLightOrigColor[i], true);
                }
            }
        }

        if(CorePoseMesh)
        {
            for(int32 Slot : {0, 2})
                if(Slot < CorePoseMesh->GetNumMaterials())
                {
                    UMaterialInterface* Target = bOutdoor && RT_PadMetalOutdoor ? RT_PadMetalOutdoor.Get() : (Slot < SavedCoreMats.Num() ? SavedCoreMats[Slot].Get() : nullptr);
                    if(Target) CorePoseMesh->SetMaterial(Slot, Target);
                }
            if(1 < CorePoseMesh->GetNumMaterials())
            {
                UMaterialInterface* Target = bOutdoor && RT_CoreBevelOutdoor ? RT_CoreBevelOutdoor.Get() : (1 < SavedCoreMats.Num() ? SavedCoreMats[1].Get() : nullptr);
                if(Target) CorePoseMesh->SetMaterial(1, Target);
            }
        }
    }

    if(CorePoseMesh && CoreAnimSeq && CorePoseMesh->GetSkinnedAsset())
    {
        const FReferenceSkeleton& MeshRefSkel = CorePoseMesh->GetSkinnedAsset()->GetRefSkeleton();
        const TArray<FTransform>& RefPose = MeshRefSkel.GetRefBonePose();
        const int32 NumBones = MeshRefSkel.GetNum();
        const USkeleton* AnimSkel = CoreAnimSeq->GetSkeleton();
        const float PlayLen = CoreAnimSeq->GetPlayLength();
        const double SampleTime = (PlayLen > 1e-4f) ? FMath::Fmod(FMath::Max(0.0, Seconds), (double)PlayLen) : 0.0;
        const FAnimExtractContext ExtractCtx(SampleTime, true);
        if(CorePoseMesh->BoneSpaceTransforms.Num() != NumBones)
            CorePoseMesh->AllocateTransformData();
        for(int32 i = 0; i < NumBones && i < CorePoseMesh->BoneSpaceTransforms.Num(); ++i)
        {
            const int32 SkelBoneIdx = AnimSkel ? AnimSkel->GetReferenceSkeleton().FindBoneIndex(MeshRefSkel.GetBoneName(i)) : i;
            if(SkelBoneIdx != INDEX_NONE)
                CoreAnimSeq->GetBoneTransform(CorePoseMesh->BoneSpaceTransforms[i], FSkeletonPoseBoneIndex(SkelBoneIdx), ExtractCtx, false);
            else
                CorePoseMesh->BoneSpaceTransforms[i] = RefPose[i];
        }
        CorePoseMesh->RefreshBoneTransforms();
    }

    for(const TCHAR* MechName : {TEXT("SK_jijia_1216_001_5"), TEXT("SK_jijia_1216_2")})
    {
        if(ASkeletalMeshActor* Mech = SourceActor<ASkeletalMeshActor>(W, MechName, TEXT("Level_MMD")))
        {
            if(USkeletalMeshComponent* Comp = Mech->GetSkeletalMeshComponent())
            {
                if(UAnimSingleNodeInstance* Single = Comp->GetSingleNodeInstance())
                {
                    if(const UAnimSequenceBase* Seq = Cast<UAnimSequenceBase>(Single->GetCurrentAsset()))
                    {
                        const float Len = Seq->GetPlayLength();
                        if(Len > 1e-4f)
                        {
                            Single->SetPlaying(false);
                            Single->SetPosition(FMath::Fmod(float(FMath::Max(0.0, Seconds)), Len), false);
                        }
                    }
                }
            }
        }
    }

    if(EmberInstances)
    {
        if(!bOutdoor)
        {
            if(EmberInstances->GetInstanceCount() > 0) EmberInstances->ClearInstances();
            EmberInstances->SetVisibility(false);
        }
        else
        {
            FVector CamLoc(0.0, 2600.0, 50.0);
            if(Master.IsValid() && Master->GetSequencePlayer())
                if(UCameraComponent* Cam = Master->GetSequencePlayer()->GetActiveCameraComponent())
                    CamLoc = Cam->GetComponentLocation();

            constexpr int32 NumEmbers = 140;
            TArray<FTransform> Xforms;
            Xforms.Reserve(NumEmbers);
            auto Hash01 = [](uint32 S) -> float {
                S ^= S >> 16; S *= 0x7feb352du; S ^= S >> 15; S *= 0x846ca68bu; S ^= S >> 16;
                return float(S & 0x00FFFFFFu) / float(0x01000000u);
            };
            for(int32 i = 0; i < NumEmbers; ++i)
            {
                const float r0 = Hash01(uint32(i) * 73u + 11u);
                const float r1 = Hash01(uint32(i) * 197u + 37u);
                const float r2 = Hash01(uint32(i) * 353u + 89u);
                const float r3 = Hash01(uint32(i) * 577u + 149u);
                const float r4 = Hash01(uint32(i) * 821u + 211u);

                const float Period = 2.6f + r3 * 1.4f;
                const float Phase = FMath::Fmod(float(Seconds) / Period + r0, 1.0f);
                const float Fade = FMath::Sin(PI * Phase);

                FVector BasePos;
                if(i < 110)
                {
                    // Dense rising golden ember arc on the left/lower-left & right rim around SK_Core sphere.
                    const bool bLeftCluster = (i < 82);
                    const float X = bLeftCluster ? (-920.f + r1 * 880.f) : (180.f + r1 * 720.f);
                    const float Y = 4150.f + r2 * 650.f;
                    const float Z0 = -560.f + r4 * 720.f;
                    BasePos = FVector(
                        X + FMath::Sin(Phase * 6.28318f + r2 * 6.0f) * 35.f,
                        Y,
                        Z0 + Phase * 520.f
                    );
                }
                else if(i < 125)
                {
                    BasePos = FVector(-3558.9f + (r1 - 0.5f) * 600.f, 6924.4f + (r2 - 0.5f) * 400.f, 3.7f - 200.f + Phase * 650.f);
                }
                else
                {
                    BasePos = FVector(3867.1f + (r1 - 0.5f) * 600.f, 7016.0f + (r2 - 0.5f) * 400.f, -28.9f - 200.f + Phase * 650.f);
                }

                const FVector ToCam = (CamLoc - BasePos).GetSafeNormal();
                const FRotator FacingRot = FRotationMatrix::MakeFromZX(ToCam, FVector::UpVector).Rotator();
                const float ScaleXY = (0.045f + 0.085f * r4) * Fade;
                const float ScaleStretch = ScaleXY * (1.45f + 1.35f * r3);
                Xforms.Emplace(FacingRot, BasePos, FVector(ScaleStretch, ScaleXY, 1.0f));
            }
            EmberInstances->SetVisibility(true);
            if(EmberInstances->GetInstanceCount() == NumEmbers)
                EmberInstances->BatchUpdateInstancesTransforms(0, Xforms, true, true, true);
            else
            {
                EmberInstances->ClearInstances();
                EmberInstances->AddInstances(Xforms, false, true);
            }
        }
    }
}
void UOriginalLightControlWorld::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);
    TickStart=FWorldDelegates::OnWorldTickStart.AddUObject(this,&UOriginalLightControlWorld::BeforeWorldTick);
    PostTick=FWorldDelegates::OnWorldPostActorTick.AddUObject(this,&UOriginalLightControlWorld::AfterWorldActors);
    TickEnd=FWorldDelegates::OnWorldTickEnd.AddUObject(this,&UOriginalLightControlWorld::AfterWorldTickEnd);
}
void UOriginalLightControlWorld::Deinitialize()
{
    FWorldDelegates::OnWorldTickStart.Remove(TickStart);
    FWorldDelegates::OnWorldPostActorTick.Remove(PostTick);
    FWorldDelegates::OnWorldTickEnd.Remove(TickEnd);
    Super::Deinitialize();
}
void UOriginalLightControlWorld::EnsureToneOverride(UWorld* W)
{
    if(!W)return;
    static TMap<int32, TObjectPtr<UMaterialInterface>> CachedMats;
    if(!bToneApplied)
    {
        CachedMats.Reset();
        TMap<int32,FString> Map;
        FString Problem;
        if(!LoadToneSlotMap(Map,Problem))
        {
            UE_LOG(LogTemp,Warning,TEXT("ToneOverride slot map unavailable (%s); the character keeps its level materials"),*Problem);
            bToneApplied=true;
            return;
        }
        for(const TPair<int32,FString>& Pair:Map)
            if(UMaterialInterface* Mat=LoadObject<UMaterialInterface>(nullptr,*Pair.Value))
                CachedMats.Add(Pair.Key,Mat);
        bToneApplied=true;
    }
    if(CachedMats.Num()==0) return;
    for(TActorIterator<ASkeletalMeshActor> It(W);It;++It)
    {
        ASkeletalMeshActor* Actor=*It;
        if(!Actor || !Actor->GetName().Contains(TEXT("Fuka1012"))) continue;
        USkeletalMeshComponent* Mesh=Actor->GetSkeletalMeshComponent();
        if(!Mesh) continue;
        if(FParse::Param(FCommandLine::Get(),TEXT("OriginalHideFuka")))
        {
            Mesh->SetVisibility(false,true);
            Actor->SetActorHiddenInGame(true);
            continue;
        }
        const int32 NumSlots=Mesh->GetNumMaterials();
        for(const TPair<int32, TObjectPtr<UMaterialInterface>>& Pair:CachedMats)
        {
            const int32 Slot=Pair.Key;
            if(Slot<0 || Slot>=NumSlots || !Pair.Value) continue;
            UMaterialInterface* Cur=Mesh->GetMaterial(Slot);
            UMaterialInstanceDynamic* MID=Cast<UMaterialInstanceDynamic>(Cur);
            const UMaterialInterface* BaseCur=MID ? MID->Parent.Get() : Cur;
            if(BaseCur==Pair.Value.Get() && (MID || !(Slot==0||Slot==1||Slot==4||Slot==5||Slot==6||Slot==7||Slot==10)))
                continue;
            Mesh->SetMaterial(Slot,Pair.Value.Get());
            if(Slot==0||Slot==1||Slot==4||Slot==5||Slot==6||Slot==7||Slot==10)
                Mesh->CreateAndSetMaterialInstanceDynamic(Slot);
        }
    }
}
void UOriginalLightControlWorld::BeforeWorldTick(UWorld* W,ELevelTick TickType,float DeltaSeconds)
{
    if(W!=GetWorld() || !W->IsGameWorld() || bExactFrozen)return;
    const double Target=ExactTimeTarget();
    if(Target<0.0)return;
    if(!Master.IsValid())
        for(TActorIterator<ALevelSequenceActor> It(W);It;++It)
            if(It->GetSequence() && It->GetSequence()->GetFName()==TEXT("LS_QianJun_Original"))
                {Master=*It;break;}
    if(!Master.IsValid() || !Master->GetSequencePlayer())return;
    ULevelSequencePlayer* Player=Master->GetSequencePlayer();
    const double Now=Player->GetCurrentTime().AsSeconds();
    if(Now+DeltaSeconds<Target)return;
    Player->SetPlaybackPosition(FMovieSceneSequencePlaybackParams((float)Target,EUpdatePositionMethod::Jump));
    Player->Pause();
    bExactFrozen=true;
    UE_LOG(LogTemp,Display,TEXT("ExactFreeze target=%.6f now=%.6f delta=%.6f sequence=%.6f"),Target,Now,(double)DeltaSeconds,Player->GetCurrentTime().AsSeconds());
}
void UOriginalLightControlWorld::AfterWorldActors(UWorld* W,ELevelTick TickType,float DeltaSeconds)
{
    if(W!=GetWorld()||!W->IsGameWorld())return;
    EnsureToneOverride(W);
    EnsureStageRuntimeOverrides(W);
    if(!EvaluateMaster())return;
#if WITH_EDITOR
    if(FParse::Param(FCommandLine::Get(),TEXT("OriginalLightControlCheck")))
    {
        extern void CheckOriginalLightControl(UOriginalLightControlWorld*,ALevelSequenceActor*);
        CheckOriginalLightControl(this,Master.Get());
    }
#endif
}
void UOriginalLightControlWorld::AfterWorldTickEnd(UWorld* W,ELevelTick TickType,float DeltaSeconds)
{
    if(W!=GetWorld() || !W->IsGameWorld())return;
    if(!CharXformMoment1 || CharXformMoment3)return;
    CharXformMoment3=1;
    ReportFukaActors(W,TEXT("moment3-prerender"),Master.IsValid() ? Master->GetSequencePlayer() : nullptr);
}
bool UOriginalLightControlWorld::EvaluateMaster()
{
    UWorld* W=GetWorld();
    if(!W || !W->PersistentLevel || !W->PersistentLevel->GetOutermost()->GetName().Contains(TEXT("/OriginalPort/Stage/Level_MMD/")))return false;
    if(!Master.IsValid())
        for(TActorIterator<ALevelSequenceActor> It(W);It;++It)
            if(It->GetSequence() && It->GetSequence()->GetFName()==TEXT("LS_QianJun_Original"))
                {Master=*It;break;}
    if(!Master.IsValid() || !Master->GetSequencePlayer())return false;
    ULevelSequencePlayer* Player=Master->GetSequencePlayer();
    const FQualifiedFrameTime At=Player->GetCurrentTime();
    const int32 Tick=At.ConvertTo(FFrameRate(24000,1)).FloorToFrame().Value;
    LastSourceTick=Tick;
    ApplyFukaSlotParameters(W,Tick);
    if(Tick < -800 || Tick >= 7274000 || !Sample(bExclusiveOwnedBySequencer,Tick,0))return false;
    AActor* Root=SourceActor<AActor>(W,TEXT("CharGroupRoot"),TEXT("L_FukaClockInputs"));
    if(!Root)return false;
    ALight* KeyLight=SourceActor<ALight>(W,TEXT("Cha_Light2"),TEXT("L_FukaClockInputs"));
    ALight* RimLight=SourceActor<ALight>(W,TEXT("SpotLight_5"),TEXT("L_FukaClockInputs"));
    const double Seconds=At.AsSeconds();
    const FTransform RootBefore=Root->GetActorTransform();
    bool bAppliedThisTick=false;
    const int32 Index=Sample(SnapShotIndex,Tick,10);
    if(Index>=0 && Index<UE_ARRAY_COUNT(Snapshots) && (Index!=AppliedSnapshot || PreviousRoot.Get()!=Root))
    {
        const Snap& Shot=Snapshots[Index];
        Root->SetActorLocationAndRotation(Shot.Position,Shot.Rotation,false,nullptr,ETeleportType::TeleportPhysics);
        ALight* Lamps[]={KeyLight,RimLight};
        for(int32 I=0;I<2;++I)
            if(Lamps[I])
            {
                const SnapshotLight& L=Shot.Lamps[I];
                Lamps[I]->SetActorLocationAndRotation(L.Position,L.Rotation,false,nullptr,ETeleportType::TeleportPhysics);
                Lamps[I]->GetLightComponent()->SetIntensity(L.Intensity);
                Lamps[I]->GetLightComponent()->SetLightColor(FLinearColor(L.Color),true);
            }
        AppliedSnapshot=Index;PreviousRoot=Root;
        bAppliedThisTick=true;
    }
    if(CharXformMoment1==0 && CharXformWanted(Seconds))
    {
        CharXformMoment1=1;
        UE_LOG(LogTemp,Display,TEXT("CharXform moment1-loader seconds=%.6f tick=%d snapshotIndex=%d appliedSnapshot=%d appliedThisTick=%d rootBefore %s rootAfter %s"),
            Seconds,Tick,Index,AppliedSnapshot,bAppliedThisTick ? 1 : 0,*JoinedTransform(RootBefore),*JoinedTransform(Root->GetActorTransform()));
        if(Index>=0 && Index<UE_ARRAY_COUNT(Snapshots))
            UE_LOG(LogTemp,Display,TEXT("CharXform moment1-loader recordedSnapshot %d position %s rotation %s"),
                Index,*Snapshots[Index].Position.ToString(),*Snapshots[Index].Rotation.ToString());
        ReportFukaActors(W,TEXT("moment2-postanim"),Player);
    }
    const int32 Mode=Sample(LightMode,Tick,1)%3;
    if(Mode<0)return false;
    LastLightMode=Mode;
    // The source computes Y live after its valid-wizard/exclusive gate; Outdoor's authored
    // bool is overwritten in both branches before the color/indirect-lighting updates.
    EffectiveOutdoor=Root->GetActorLocation().Y>1800.0;
    if(RimLight)RimLight->GetLightComponent()->SetLightColor(FLinearColor::Black,true);
    SetTagged(W,TEXT("MainLight"),MainLightColor[Mode]);
    SetTagged(W,TEXT("BLightUP"),TopLightColor[Mode]);
    const IConsoleVariable* HdrCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.HDR.EnableHDROutput"));
    const bool bNativeHDR = HdrCVar && HdrCVar->GetInt() != 0;
    const bool bPostTransitionMode0 = (Mode == 0 && Seconds >= 35.0);
    if(!EffectiveOutdoor)
    {
        // Mode 0 before 35s (28.30): warm-neutral MainLightUP keeps corridor bright & neutral.
        // Mode 0 after 35s (51.96): strong lavender MainLightUP + GI lifts shadow walls & softens capsule bay PSNR.
        // Mode 1 (34.40): LightSource.inl turns MainLight off; keep MainLightUP minimal & cobalt-blue.
        const FLinearColor IndoorFillCol = (Mode == 0)
            ? (bPostTransitionMode0 ? FLinearColor(0.16f, 0.28f, 1.0f, 1.0f) : FLinearColor(0.24f, 0.42f, 1.0f, 1.0f))
            : (bNativeHDR ? FLinearColor(0.18f, 0.34f, 1.0f, 1.0f) : FLinearColor(0.18f, 0.34f, 1.0f, 1.0f));
        if(Mode == 0)
            SetTagged(W,TEXT("MainLight"), bPostTransitionMode0
                ? FLinearColor(0.30f, 0.28f, 0.58f, 1.0f)
                : (bNativeHDR ? FLinearColor(1.0f, 0.94f, 0.93f, 1.0f) : FLinearColor(1.0f, 0.94f, 0.93f, 1.0f)));
        SetTagged(W,TEXT("BLightUP"),IndoorFillCol);
        for(TActorIterator<ALight> It(W); It; ++It)
        {
            ALight* L = *It;
            if(!L || !IsSourceLevel(L, TEXT("Level_MMD"))) continue;
            const FString LN = L->GetName();
            if(LN.StartsWith(TEXT("BTopLight")) || LN.StartsWith(TEXT("floorLight")))
            {
                if(ULightComponent* LC = L->GetLightComponent())
                    LC->SetLightColor(IndoorFillCol, true);
            }
            else if(LN == TEXT("MainLightUP"))
            {
                if(ULightComponent* LC = L->GetLightComponent())
                {
                    if(Mode == 0)
                    {
                        LC->SetIntensity(bPostTransitionMode0 ? 240.f : (bNativeHDR ? 228.f : 235.f));
                        LC->SetLightColor(bPostTransitionMode0
                            ? FLinearColor(0.68f, 0.64f, 1.0f, 1.0f)
                            : (bNativeHDR ? FLinearColor(1.0f, 0.90f, 0.89f, 1.0f) : FLinearColor(1.0f, 0.90f, 0.90f, 1.0f)), true);
                    }
                    else
                    {
                        LC->SetIntensity(bNativeHDR ? 25.f : 32.f);
                        LC->SetLightColor(bNativeHDR ? FLinearColor(0.22f, 0.36f, 1.0f, 1.0f) : FLinearColor(0.22f, 0.36f, 1.0f, 1.0f), true);
                    }
                }
            }
        }
    }
    SetMesh(SourceActor<AStaticMeshActor>(W,TEXT("MMD_WhiteLight2_2"),TEXT("Level_MMD")),MainLightMaterial[Mode],true);
    SetMesh(SourceActor<AStaticMeshActor>(W,TEXT("MMD_WhiteLight_240"),TEXT("Level_MMD")),TopLightMaterial[Mode],false);
    if(KeyLight)KeyLight->GetLightComponent()->SetLightColor(Cha_LightColor[Mode],true);
    APostProcessVolume* Volume=SourceActor<APostProcessVolume>(W,TEXT("PostProcessVolume_2"),TEXT("Level_MMD"));
    if(Volume)
    {
        Volume->Settings.IndirectLightingColor = bPostTransitionMode0
            ? (bNativeHDR ? FLinearColor(0.92f, 0.86f, 0.96f, 1.0f) : FLinearColor(0.84f, 0.80f, 1.0f, 1.0f))
            : FLinearColor(PostGISetColor[Mode]);
        Volume->Settings.bOverride_IndirectLightingColor=true;
        Volume->Settings.bOverride_IndirectLightingIntensity = true;
        Volume->Settings.IndirectLightingIntensity = bPostTransitionMode0
            ? (bNativeHDR ? 2.85f : 2.6f)
            : (EffectiveOutdoor ? 1.55f : 1.0f);
        const bool bSdrOutdoor = (EffectiveOutdoor && !bNativeHDR);
        Volume->Settings.bOverride_ColorGainShadows = bPostTransitionMode0 || bSdrOutdoor;
        Volume->Settings.ColorGainShadows = bSdrOutdoor
            ? FVector4(0.78f, 0.76f, 0.76f, 1.0f)
            : (bNativeHDR ? FVector4(1.92f, 1.84f, 1.76f, 1.0f) : FVector4(1.80f, 1.76f, 1.82f, 1.0f));
        Volume->Settings.bOverride_ColorCorrectionShadowsMax = bPostTransitionMode0 || bSdrOutdoor;
        Volume->Settings.ColorCorrectionShadowsMax = bSdrOutdoor ? 0.22f : (bNativeHDR ? 0.22f : 0.16f);
        Volume->Settings.bOverride_ColorGainHighlights = bSdrOutdoor;
        Volume->Settings.ColorGainHighlights = FVector4(0.57f, 0.92f, 0.96f, 1.0f);
        Volume->Settings.bOverride_ColorCorrectionHighlightsMin = bSdrOutdoor;
        Volume->Settings.ColorCorrectionHighlightsMin = 0.45f;
        Volume->Settings.bOverride_ColorOffsetShadows = false;
        Volume->Settings.bOverride_ColorOffset = false;
        Volume->Settings.bOverride_ColorSaturation = true;
        Volume->Settings.ColorSaturation = EffectiveOutdoor
            ? (bNativeHDR ? FVector4(0.96f, 1.00f, 1.04f, 0.91f) : FVector4(0.86f, 1.00f, 0.95f, 1.00f))
            : FVector4(1.0f, 0.99f, bNativeHDR ? (bPostTransitionMode0 ? 0.98f : 1.00f) : (Mode == 1 ? 1.02f : 0.98f), bNativeHDR ? (bPostTransitionMode0 ? 0.84f : 0.94f) : (Mode == 1 ? 0.78f : 0.46f));
    }
    if(EffectiveOutdoor)
    {
        if(KeyLight)KeyLight->GetLightComponent()->SetLightColor(FLinearColor(0.651406f,0.623961f,0.533277f,1),true);
        if(RimLight)RimLight->GetLightComponent()->SetLightColor(FLinearColor(1,0.250158f,0.088656f,1),true);
        if(Volume)Volume->Settings.IndirectLightingColor=FLinearColor(0.05448f,0.084376f,0.283149f,1);
    }
    if(UMaterialParameterCollection* FukaMPC=LoadObject<UMaterialParameterCollection>(nullptr,TEXT("/Game/OriginalPort/Characters/MPC_FukaLight.MPC_FukaLight")))
    {
        if(UMaterialParameterCollectionInstance* FukaInst=W->GetParameterCollectionInstance(FukaMPC))
        {
            const FVector FukaCenter=Root->GetActorLocation()+FVector(0.0,0.0,130.0);
            auto EvalSpotIrradiance=[&FukaCenter](ALight* Lamp,FVector& OutDir,FLinearColor& OutIrradiance,float ToneIntensityOverride=-1.f){
                if(!Lamp || !Lamp->GetLightComponent())
                {
                    OutDir=FVector(0.360918f,0.903945f,0.229393f);
                    OutIrradiance=FLinearColor(0.f,0.f,0.f,0.f);
                    return;
                }
                const ULightComponent* Comp=Lamp->GetLightComponent();
                const FVector ToLight=Lamp->GetActorLocation()-FukaCenter;
                OutDir=ToLight.GetSafeNormal();
                const float DistSq=float(ToLight.SizeSquared());
                float InvR=0.001f;
                const auto* PointComp=Cast<UPointLightComponent>(Comp);
                if(PointComp && PointComp->AttenuationRadius>1.f) InvR=1.f/PointComp->AttenuationRadius;
                const float RatioSq=DistSq*InvR*InvR;
                float DistAtten=0.f;
                if(PointComp && !PointComp->bUseInverseSquaredFalloff)
                    DistAtten=(RatioSq>=1.f) ? 0.f : FMath::Pow(FMath::Max(1e-6f,1.f-RatioSq),PointComp->LightFalloffExponent);
                else
                    DistAtten=FMath::Square(FMath::Max(0.f,1.f-RatioSq*RatioSq))/(DistSq+1.f);
                float SpotAtten=1.f;
                if(const auto* SpotComp=Cast<USpotLightComponent>(Comp))
                {
                    const float CosOuter=FMath::Cos(FMath::DegreesToRadians(SpotComp->OuterConeAngle));
                    const float CosInner=FMath::Cos(FMath::DegreesToRadians(SpotComp->InnerConeAngle));
                    const float CosAngle=float(FVector::DotProduct(-OutDir,Lamp->GetActorForwardVector()));
                    SpotAtten=FMath::Square(FMath::Clamp((CosAngle-CosOuter)/FMath::Max(1e-4f,CosInner-CosOuter),0.f,1.f));
                }
                const float Atten=DistAtten*SpotAtten;
                const float EffectiveIntensity=(ToneIntensityOverride>=0.f && Comp->Intensity>0.f) ? ToneIntensityOverride : Comp->Intensity;
                const FLinearColor BaseCol=Comp->GetLightColor()*EffectiveIntensity*(Atten/PI);
                OutIrradiance=FLinearColor(BaseCol.R,BaseCol.G,BaseCol.B,Atten);
            };
            FVector KeyDir;
            FLinearColor KeyCol;
            EvalSpotIrradiance(KeyLight,KeyDir,KeyCol,-1.f);
            KeyCol *= (EffectiveOutdoor ? 0.34f : 0.58f);
            FVector RimDir;
            FLinearColor RimCol;
            EvalSpotIrradiance(RimLight,RimDir,RimCol,-1.f);
            RimCol *= 0.55f;
            if(!EffectiveOutdoor) RimCol=FLinearColor(0.f,0.f,0.f,0.f);
            const FLinearColor IndCol=Volume ? Volume->Settings.IndirectLightingColor : FLinearColor(PostGISetColor[Mode]);
            FukaInst->SetVectorParameterValue(TEXT("KeyLightDir"),FLinearColor(float(KeyDir.X),float(KeyDir.Y),float(KeyDir.Z),KeyLight ? KeyLight->GetLightComponent()->Intensity : 25.f));
            FukaInst->SetVectorParameterValue(TEXT("KeyLightColor"),KeyCol);
            FukaInst->SetVectorParameterValue(TEXT("RimLightDir"),FLinearColor(float(RimDir.X),float(RimDir.Y),float(RimDir.Z),RimLight ? RimLight->GetLightComponent()->Intensity : 60.f));
            FukaInst->SetVectorParameterValue(TEXT("RimLightColor"),RimCol);
            FukaInst->SetVectorParameterValue(TEXT("IndirectColor"),FLinearColor(IndCol.R,IndCol.G,IndCol.B,1.f));
            FukaInst->SetScalarParameterValue(TEXT("LightMode"),float(Mode));
            FukaInst->SetScalarParameterValue(TEXT("OutdoorActive"),EffectiveOutdoor ? 1.f : 0.f);
        }
    }
    UpdateStageRuntimeState(W, Seconds, EffectiveOutdoor);
    return true;
}
