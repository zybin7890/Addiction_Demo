#pragma once
#include "Animation/AnimSingleNodeInstance.h"
#include "Components/ActorComponent.h"
#include "Curves/CurveFloat.h"
#include "FukaSourceTime.generated.h"

class ASkeletalMeshActor;
UCLASS()
class ORIGINALFUKACLOCK_API UFukaSourceAnimInstance : public UAnimSingleNodeInstance
{
    GENERATED_BODY()
public:
    UPROPERTY(Interp, BlueprintReadOnly, Category="Source animation")
    float CurrentClipTime = 0.f;
    UFUNCTION(BlueprintCallable, Category="Source animation")
    void SetCurrentClipTime(float InValue);
    virtual void NativeInitializeAnimation() override;
};

USTRUCT(BlueprintType)
struct FFukaMorphCurveBinding
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, BlueprintReadWrite,Category="Morph") FName Target;
    UPROPERTY(EditAnywhere, BlueprintReadWrite,Category="Morph") TObjectPtr<UCurveFloat> Curve;
};

UCLASS(ClassGroup=(Animation), meta=(BlueprintSpawnableComponent))
class ORIGINALFUKACLOCK_API UFukaSourceMorphClock : public UActorComponent
{
    GENERATED_BODY()
public:
    UPROPERTY(EditAnywhere, Interp, BlueprintReadOnly,Category="Source animation") bool bUseSequenceTrackTime = true;
    UPROPERTY(EditAnywhere, Interp, BlueprintReadOnly,Category="Source animation") float SequenceTrackTime = 0.f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite,Category="Source animation") float OffsetInSeconds = 0.f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite,Category="Source animation") TArray<FFukaMorphCurveBinding> Bindings;
    UFUNCTION(BlueprintCallable,Category="Source animation") void SetSequenceTrackTime(float InValue);
    UFUNCTION(BlueprintCallable,Category="Source animation") void SetUseSequenceTrackTime(bool bValue);
    UFUNCTION(BlueprintCallable,Category="Source animation") bool ExportSkinMatrices(const FString& FileName);
    UFUNCTION(BlueprintCallable,Category="Source animation") static UFukaSourceMorphClock* Install(ASkeletalMeshActor* Actor);
};

