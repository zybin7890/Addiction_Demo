#pragma once
#include "Engine/GameViewportClient.h"
#include "Subsystems/WorldSubsystem.h"
#include "OriginalPerformanceWorld.generated.h"

class ULevelSequencePlayer;
class APostProcessVolume;
class SViewport;

UCLASS()
class ORIGINALPERFORMANCE_API UOriginalGameViewportClient : public UGameViewportClient
{
    GENERATED_BODY()
public:
    virtual TSharedRef<FSceneViewport> CreateViewport(TSharedPtr<SViewport> InViewportWidget) override;
};

UCLASS()
class ORIGINALPERFORMANCE_API UOriginalPerformanceWorld : public UTickableWorldSubsystem
{
    GENERATED_BODY()
public:
    virtual void OnWorldBeginPlay(UWorld& World) override;
    virtual void Tick(float DeltaTime) override;
    virtual TStatId GetStatId() const override;
private:
    void ApplySourceDisplayProfile(bool HDR, bool ChangeDisplay);
    UPROPERTY(Transient) TObjectPtr<ULevelSequencePlayer> Main;
    UPROPERTY(Transient) TObjectPtr<ULevelSequencePlayer> Audio;
    UPROPERTY(Transient) TObjectPtr<ULevelSequencePlayer> Character;
    UPROPERTY(Transient) TObjectPtr<ULevelSequencePlayer> PointLights;
    UPROPERTY(Transient) TObjectPtr<APostProcessVolume> SourcePost;
    double AudioMarkerWorld = 0.0;
    double AudioMarkerSequence = 0.0;
    double CaptureEndedAt = -1.0;
    double HeldSampleSeconds = 0.0;
    int32 NextSample = 0;
    int32 HoldStage = 0;
    float CharOffsetSeconds = 0.0f;
    bool IsStage = false;
    bool Started = false;
    bool CaptureVerification = false;
    bool SourceHDR = false;
    // Verification-only: apply the HDR profile grade while keeping the SDR display path so the
    // 4K capture stays a PNG (the HDR path reads back EXR through a GPU->CPU copy that returns zero).
    bool GradeOnlyHDR = false;
    bool HasExposureOverride = false;
    bool HasBloomOverride = false;
    float ExposureOverride = 0.f;
    float BloomOverride = 0.f;
};