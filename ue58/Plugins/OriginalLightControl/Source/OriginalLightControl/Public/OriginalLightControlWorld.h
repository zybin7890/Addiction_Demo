#pragma once
#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "OriginalLightControlWorld.generated.h"
class ALevelSequenceActor;
class UAnimSequence;
class UInstancedStaticMeshComponent;
class UMaterialInterface;
class UPoseableMeshComponent;

UCLASS()
class ORIGINALLIGHTCONTROL_API UOriginalLightControlWorld : public UWorldSubsystem
{
    GENERATED_BODY()
public:
    virtual void Initialize(FSubsystemCollectionBase& Collection) override;
    virtual void Deinitialize() override;
    UFUNCTION(BlueprintCallable,Category="Original Light Control") bool EvaluateMaster();
    UFUNCTION(BlueprintPure,Category="Original Light Control") int32 GetLastLightMode() const { return LastLightMode; }
    UFUNCTION(BlueprintPure,Category="Original Light Control") int32 GetAppliedSnapshot() const { return AppliedSnapshot; }
    UFUNCTION(BlueprintPure,Category="Original Light Control") bool GetEffectiveOutdoor() const { return EffectiveOutdoor; }
    UFUNCTION(BlueprintPure,Category="Original Light Control") int32 GetLastSourceTick() const { return LastSourceTick; }
private:
    // -OriginalToneSlots=<file>: replaces the character's slot materials with the rebuilt tone chain.
    // Runs once, as soon as the character actor and its mesh are registered.
    void EnsureToneOverride(UWorld* World);
    void EnsureStageRuntimeOverrides(UWorld* World);
    void UpdateStageRuntimeState(UWorld* World, double Seconds, bool bOutdoor);
    void BeforeWorldTick(UWorld* World, ELevelTick TickType,float DeltaSeconds);
    void AfterWorldActors(UWorld* World, ELevelTick TickType,float DeltaSeconds);
    void AfterWorldTickEnd(UWorld* World, ELevelTick TickType,float DeltaSeconds);
    FDelegateHandle TickStart;
    FDelegateHandle PostTick;
    FDelegateHandle TickEnd;
    bool bExactFrozen=false;
    bool bToneApplied=false;
    bool bStageRuntimeApplied=false;
    int32 LastOutdoorMeshState=INDEX_NONE;
    TWeakObjectPtr<ALevelSequenceActor> Master;
    TWeakObjectPtr<AActor> PreviousRoot;
    UPROPERTY(Transient) TObjectPtr<UPoseableMeshComponent> CorePoseMesh = nullptr;
    UPROPERTY(Transient) TObjectPtr<UAnimSequence> CoreAnimSeq = nullptr;
    UPROPERTY(Transient) TObjectPtr<UInstancedStaticMeshComponent> EmberInstances = nullptr;
    UPROPERTY(Transient) TObjectPtr<UMaterialInterface> RT_OutC1 = nullptr;
    UPROPERTY(Transient) TObjectPtr<UMaterialInterface> RT_OutC2 = nullptr;
    UPROPERTY(Transient) TObjectPtr<UMaterialInterface> RT_OutNami = nullptr;
    UPROPERTY(Transient) TObjectPtr<UMaterialInterface> RT_WarringLine = nullptr;
    UPROPERTY(Transient) TObjectPtr<UMaterialInterface> RT_SphereFX = nullptr;
    UPROPERTY(Transient) TObjectPtr<UMaterialInterface> RT_OutGlass = nullptr;
    UPROPERTY(Transient) TObjectPtr<UMaterialInterface> RT_OutGlass2 = nullptr;
    UPROPERTY(Transient) TObjectPtr<UMaterialInterface> RT_BLightOutdoor = nullptr;
    UPROPERTY(Transient) TObjectPtr<UMaterialInterface> RT_CoreBevelOutdoor = nullptr;
    UPROPERTY(Transient) TObjectPtr<UMaterialInterface> RT_CabinGlowIndoor = nullptr;
    UPROPERTY(Transient) TObjectPtr<UMaterialInterface> RT_CenterSphere = nullptr;
    UPROPERTY(Transient) TObjectPtr<UMaterialInterface> RT_CenterFloor = nullptr;
    UPROPERTY(Transient) TObjectPtr<UMaterialInterface> RT_PadMetalOutdoor = nullptr;
    UPROPERTY(Transient) TObjectPtr<UMaterialInterface> RT_BlisterEmber = nullptr;
    UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInterface>> SavedCoreMats;
    UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInterface>> SavedOutC56Mats;
    UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInterface>> SavedOutM41Mats;
    UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInterface>> SavedOutC2Mats;
    TArray<TWeakObjectPtr<class UMeshComponent>> DynamicSwapComps;
    TArray<int32> DynamicSwapSlots;
    UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInterface>> DynamicSwapOrigMats;
    UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInterface>> DynamicSwapOutdoorMats;
    TArray<TWeakObjectPtr<class ULightComponent>> OutdoorTonedLights;
    TArray<float> OutdoorLightOrigIntensity;
    TArray<FLinearColor> OutdoorLightOrigColor;
    int32 LastHoloBoundState=INDEX_NONE;
    int32 LastLightMode=INDEX_NONE,AppliedSnapshot=INDEX_NONE,LastSourceTick=INDEX_NONE;
    bool EffectiveOutdoor=false;
};
