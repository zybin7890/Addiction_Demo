#include "OriginalPerformanceWorld.h"
#include "Camera/CameraComponent.h"
#include "Channels/MovieSceneFloatChannel.h"
#include "CineCameraComponent.h"
#include "Components/AudioComponent.h"
#include "Components/PointLightComponent.h"
#include "Engine/PointLight.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "InputCoreTypes.h"
#include "Misc/App.h"
#include "OriginalLightControlWorld.h"
#include "Materials/MaterialParameterCollection.h"
#include "Materials/MaterialParameterCollectionInstance.h"
#include "Materials/MaterialInterface.h"
#include "Materials/Material.h"
#include "MaterialShared.h"
#include "Misc/FileHelper.h"
#include "HAL/FileManager.h"
#include "HDRHelper.h"
#include "Slate/SceneViewport.h"
#include "Widgets/SWindow.h"
#include "GenericPlatform/GenericWindow.h"
#include "LevelSequence.h"
#include "LevelSequenceActor.h"
#include "LevelSequencePlayer.h"
#include "Misc/CommandLine.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "UnrealClient.h"
#if WITH_EDITOR
#include "ShaderCompiler.h"
#endif
#include "Sound/SoundBase.h"
#include "UObject/UObjectIterator.h"

IMPLEMENT_MODULE(FDefaultModuleImpl, OriginalPerformance)
DEFINE_LOG_CATEGORY_STATIC(LogOriginalPerformance, Log, All);

class FOriginalSceneViewport final : public FSceneViewport
{
public:
    explicit FOriginalSceneViewport(const TSharedPtr<SViewport>& Widget)
        : FSceneViewport(Widget)
    {
    }

    static TSharedRef<FSceneViewport> CreateViewport(const TStrongPtrVariant<FViewportClient>& InClient, const TSharedPtr<SViewport>& Widget)
    {
        return FSceneViewport::Create<FOriginalSceneViewport>(InClient, Widget);
    }

    virtual EDisplayOutputFormat GetDisplayOutputFormat() const override
    {
        if (ShouldForceHDR())
        {
            return EDisplayOutputFormat::HDR_ACES_1000nit_ST2084;
        }
        return FSceneViewport::GetDisplayOutputFormat();
    }

    virtual EDisplayColorGamut GetDisplayColorGamut() const override
    {
        if (ShouldForceHDR())
        {
            static const auto CVarGamut = IConsoleManager::Get().FindTConsoleVariableDataInt(TEXT("r.HDR.Display.ColorGamut"));
            const int32 Gamut = CVarGamut ? CVarGamut->GetValueOnAnyThread() : 4;
            return static_cast<EDisplayColorGamut>(FMath::Clamp(Gamut, 0, int32(EDisplayColorGamut::MAX) - 1));
        }
        return FSceneViewport::GetDisplayColorGamut();
    }

    virtual bool GetSceneHDREnabled() const override
    {
        if (ShouldForceHDR())
        {
            return true;
        }
        return FSceneViewport::GetSceneHDREnabled();
    }

    virtual float GetMinimumLuminanceInNits() const override
    {
        if (ShouldForceHDR())
        {
            return 0.0001f;
        }
        return FSceneViewport::GetMinimumLuminanceInNits();
    }

    virtual float GetMaximumLuminanceInNits() const override
    {
        if (ShouldForceHDR())
        {
            return 1000.f;
        }
        return FSceneViewport::GetMaximumLuminanceInNits();
    }

    virtual float GetMaximumFullFrameLuminanceInNits() const override
    {
        if (ShouldForceHDR())
        {
            return 1000.f;
        }
        return FSceneViewport::GetMaximumFullFrameLuminanceInNits();
    }

    virtual ESlateViewportDynamicRange GetViewportDynamicRange() const override
    {
        if (ShouldForceHDR())
        {
            return ESlateViewportDynamicRange::HDR;
        }
        return FSceneViewport::GetViewportDynamicRange();
    }

private:
    bool ShouldForceHDR() const
    {
        if (FSceneViewport::GetSceneHDREnabled())
        {
            return false;
        }
        static const auto CVarHDROutput = IConsoleManager::Get().FindTConsoleVariableDataInt(TEXT("r.HDR.EnableHDROutput"));
        static const auto CVarOutputDevice = IConsoleManager::Get().FindTConsoleVariableDataInt(TEXT("r.HDR.Display.OutputDevice"));
        const bool bHDROn = CVarHDROutput && CVarHDROutput->GetValueOnAnyThread() != 0;
        const int32 Dev = CVarOutputDevice ? CVarOutputDevice->GetValueOnAnyThread() : 0;
        return bHDROn && (Dev == 3 || Dev == 4);
    }
};

TSharedRef<FSceneViewport> UOriginalGameViewportClient::CreateViewport(TSharedPtr<SViewport> InViewportWidget)
{
    return FOriginalSceneViewport::CreateViewport(this, InViewportWidget);
}

static float OriginalScreenOpacity(FFrameTime Time)
{
    static const FMovieSceneFloatChannel Channel = [] {
        struct FKey { int32 Tick; float Value; float Arrive; float Leave; };
        static constexpr FKey Source[] = {
            #include "ScreenOpacity.inl"
        };
        FMovieSceneFloatChannel Result;
        Result.SetTickResolution(FFrameRate(60000,1));
        Result.PreInfinityExtrap = Result.PostInfinityExtrap = RCCE_Constant;
        Result.SetDefault(1.f);
        TArray<FFrameNumber> Times;
        TArray<FMovieSceneFloatValue> Values;
        for (const FKey& SourceKey : Source)
        {
            Times.Add(FFrameNumber(SourceKey.Tick));
            FMovieSceneFloatValue& Key = Values.Emplace_GetRef(SourceKey.Value);
            Key.Tangent.ArriveTangent = SourceKey.Arrive;
            Key.Tangent.LeaveTangent = SourceKey.Leave;
        }
        Result.Set(MoveTemp(Times),MoveTemp(Values));
        return Result;
    }();
    float Opacity = 0.f;
    Channel.Evaluate(Time,Opacity);
    return Opacity;
}

void UOriginalPerformanceWorld::ApplySourceDisplayProfile(bool HDR, bool ChangeDisplay)
{
    UWorld* World = GetWorld();
    UMaterialParameterCollection* Profile = LoadObject<UMaterialParameterCollection>(nullptr,
        TEXT("/Game/OriginalPort/Profile_HDRControll.Profile_HDRControll"));
    if (!Profile) return;
    UMaterialParameterCollectionInstance* Parameters = World->GetParameterCollectionInstance(Profile);
    if (!Parameters) return;
    // Values are the original BP_HDRControll defaults with Level_MMD's placed overrides.
    // The original HDR call passes its SleepCapsule and HoloGraphics colors in this order.
    bool Bound = Parameters->SetVectorParameterValue(TEXT("CharacterColor"), HDR ? FLinearColor(10.546875f,14.109372f,15.f,1.f) : FLinearColor(0.f,11.f,14.f,1.f));
    Bound &= Parameters->SetVectorParameterValue(TEXT("HoloGraphicsColor"), HDR ? FLinearColor(.95f,1.73f,10.f,1.f) : FLinearColor(1.f,1.f,0.f,1.f));
    Bound &= Parameters->SetVectorParameterValue(TEXT("SleepCapsuleColor"), HDR ? FLinearColor(2.f,.75f,0.f,1.f) : FLinearColor(.57f,1.038f,6.f,1.f));
    Bound &= Parameters->SetVectorParameterValue(TEXT("RayColor"), HDR ? FLinearColor(0.f,.027822f,.501f,.5f) : FLinearColor(0.f,.145650f,.971f,.5f));
    Bound &= Parameters->SetVectorParameterValue(TEXT("TerrainColor"), HDR ? FLinearColor(0.f,.073359f,.896f,.5f) : FLinearColor(0.f,.054267f,.407f,.5f));
    Bound &= Parameters->SetScalarParameterValue(TEXT("UIIntensity"), HDR ? 5.f : 1.f);
    float AppliedEV = 1.f;
    float AppliedBloom = HDR ? 0.62f : 0.52f;
    float AppliedSatW = 1.f;
    int32 Volumes = 0;
    for (TActorIterator<APostProcessVolume> It(World); It; ++It)
    {
        FPostProcessSettings& Settings = It->Settings;
        const bool SourceBlend = Settings.WeightedBlendables.Array.ContainsByPredicate([](const FWeightedBlendable& Entry) {
            return Entry.Object && Entry.Object->GetPathName() == TEXT("/Game/OriginalPort/Environment/Material/M_Post_Inst.M_Post_Inst");
        });
        if (!SourceBlend) continue;
        SourcePost = *It;
#if WITH_EDITOR
        if (FParse::Param(FCommandLine::Get(),TEXT("OriginalMaterialSourceProbe")))
        {
            auto* Interface=Cast<UMaterialInterface>(Settings.WeightedBlendables.Array[0].Object);
            UMaterial* Parent=Interface ? Interface->GetMaterial() : nullptr;
            FMaterialResource* Resource=Parent ? Parent->GetMaterialResource(GMaxRHIShaderPlatform) : nullptr;
            FString Code;
            const bool Generated=Resource && Resource->GetMaterialExpressionSource(Code);
            if (Generated) FFileHelper::SaveStringToFile(Code,*(FPaths::ProjectSavedDir()/TEXT("CMD003-PostSource.hlsl")));
            const FMaterialShaderMap* Map=Resource ? Resource->GetGameThreadShaderMap() : nullptr;
            float Black=0.f;
            Parameters->GetScalarParameterValue(TEXT("BlackScreen"), Black);
            UE_LOG(LogOriginalPerformance,Display,TEXT("M_Post source generated %d shaderMap %d usesPostInput0 %d BlackScreen %.9f"),
                Generated,Map!=nullptr,Map && Map->UsesSceneTexture(14),Black);
        }
#endif
        Settings.bOverride_BloomIntensity = true;
        const float EffectiveBloom = HasBloomOverride ? BloomOverride : (HDR ? 0.62f : 0.52f);
        Settings.BloomIntensity = EffectiveBloom;
        Settings.bOverride_BloomThreshold = true;
        Settings.BloomThreshold = 1.40f;
        const bool bSdrGradeOnly = (!ChangeDisplay && HDR);
        Settings.bOverride_FilmSlope = true;
        Settings.FilmSlope = bSdrGradeOnly ? 0.94f : 0.85f;
        Settings.bOverride_FilmShoulder = true;
        Settings.FilmShoulder = 0.24f;
        Settings.bOverride_FilmToe = true;
        Settings.FilmToe = bSdrGradeOnly ? 0.54f : 0.47f;
        Settings.bOverride_FilmWhiteClip = true;
        Settings.FilmWhiteClip = 0.0f;
        Settings.bOverride_ColorGamma = true;
        Settings.ColorGamma = FVector4(1.01f, 1.00f, 1.00f, 1.f);
        Settings.bOverride_ColorSaturation = true;
        Settings.ColorSaturation = bSdrGradeOnly ? FVector4(1.f, 0.99f, 0.98f, 0.46f) : FVector4(1.f, 0.99f, 1.00f, 0.94f);
        Settings.bOverride_ColorSaturationHighlights = false;
        Settings.bOverride_ColorGainHighlights = false;
        Settings.bOverride_ColorCorrectionHighlightsMin = false;
        Settings.bOverride_ColorCorrectionHighlightsMax = false;
        Settings.bOverride_AutoExposureMinBrightness = Settings.bOverride_AutoExposureMaxBrightness = true;
        // Original UE 4.22 sets HDR_EV=-0.55 on PostProcessVolume_2; in UE 5.8 (ExtendDefaultLuminanceRange=True +
        // AutoExposureBias=1.0), lower EV100 brightens the image: 0.68 (SDR) / 0.88 (HDR).
        const float DefaultEV = bSdrGradeOnly ? 0.68f : 0.88f;
        Settings.AutoExposureMinBrightness = Settings.AutoExposureMaxBrightness = HasExposureOverride ? ExposureOverride : DefaultEV;
        AppliedEV = Settings.AutoExposureMinBrightness;
        AppliedBloom = EffectiveBloom;
        AppliedSatW = Settings.ColorSaturation.W;
        ++Volumes;
    }
    if (ChangeDisplay && GEngine)
    {
        if (HDR)
        {
            void* OSWindow = (World && World->GetGameViewport() && World->GetGameViewport()->GetWindow().IsValid() && World->GetGameViewport()->GetWindow()->GetNativeWindow().IsValid())
                ? World->GetGameViewport()->GetWindow()->GetNativeWindow()->GetOSWindowHandle()
                : nullptr;
            if (OSWindow)
            {
#if WITH_EDITOR
                HDRAddCustomMetaData(OSWindow, EDisplayOutputFormat::HDR_ACES_1000nit_ScRGB, EDisplayColorGamut::sRGB_D65, true);
#else
                HDRAddCustomMetaData(OSWindow, EDisplayOutputFormat::HDR_ACES_1000nit_ST2084, EDisplayColorGamut::Rec2020_D65, true);
#endif
            }
            UE_LOG(LogOriginalPerformance, Display, TEXT("Applied custom 1000-nit HDR metadata OSWindow=%p"), OSWindow);
        }
        // Eight/OnUiToggleHdrOnOff uses output-device 3 in the original BP, output 7 is a separate event.
        GEngine->Exec(World, HDR ? TEXT("r.HDR.Display.ColorGamut 4") : TEXT("r.HDR.Display.ColorGamut 0"));
        GEngine->Exec(World, HDR ? TEXT("r.HDR.Display.OutputDevice 3") : TEXT("r.HDR.Display.OutputDevice 0"));
        GEngine->Exec(World, HDR ? TEXT("r.HDR.EnableHDROutput 1") : TEXT("r.HDR.EnableHDROutput 0"));
        GEngine->Exec(World, HDR ? TEXT("r.LUT.TonemappingSDRInvEOTF 1") : TEXT("r.LUT.TonemappingSDRInvEOTF -1"));
        if (HDR)
        {
            if (IConsoleVariable* MaxLum = IConsoleManager::Get().FindConsoleVariable(TEXT("r.HDR.Display.MaxLuminance")))
                MaxLum->Set(1000, ECVF_SetByCode);
            if (IConsoleVariable* OvLum = IConsoleManager::Get().FindConsoleVariable(TEXT("r.HDR.Display.OverrideOSMaxLuminance")))
                OvLum->Set(true, ECVF_SetByCode);
        }
    }
    SourceHDR = HDR;
    UE_LOG(LogOriginalPerformance, Display, TEXT("Source BP_HDRControll profile HDR %d volumeCount %d MPC6 %d EV %.2f bloom %.2f saturationW %.2f gradeOnly %d overrideEV %d %.2f overrideBloom %d %.2f"),
        HDR,Volumes,Bound,AppliedEV,AppliedBloom,AppliedSatW, GradeOnlyHDR ? 1 : 0,
        HasExposureOverride ? 1 : 0, ExposureOverride, HasBloomOverride ? 1 : 0, BloomOverride);
}

void UOriginalPerformanceWorld::OnWorldBeginPlay(UWorld& World)
{
    Super::OnWorldBeginPlay(World);
    IsStage = World.IsGameWorld() && World.GetOutermost()->GetName() == TEXT("/Game/OriginalPort/Stage/Level_MMD/Level_MMD");
    CaptureVerification = FParse::Param(FCommandLine::Get(), TEXT("OriginalCaptureTest"));
    FParse::Value(FCommandLine::Get(), TEXT("OriginalCharOffset="), CharOffsetSeconds);
    double ExactDummy = 0.0;
    const bool SilentRun = CaptureVerification
        || FParse::Param(FCommandLine::Get(), TEXT("RenderOffscreen"))
        || FParse::Param(FCommandLine::Get(), TEXT("OriginalSilent"))
        || FApp::IsUnattended()
        || FParse::Value(FCommandLine::Get(), TEXT("OriginalExactTime="), ExactDummy);
    if (SilentRun)
    {
        FApp::SetVolumeMultiplier(0.0001f);
    }
}

TStatId UOriginalPerformanceWorld::GetStatId() const
{
    RETURN_QUICK_DECLARE_CYCLE_STAT(UOriginalPerformanceWorld, STATGROUP_Tickables);
}

void UOriginalPerformanceWorld::Tick(float DeltaTime)
{
    if (!IsStage) return;
    UWorld* World = GetWorld();
    if (!Started)
    {
        for (TActorIterator<ALevelSequenceActor> It(World); It; ++It)
        {
            ULevelSequence* Sequence = It->GetSequence();
            if (!Sequence || !It->GetSequencePlayer()) continue;
            const FName Name = Sequence->GetFName();
            if (Name == TEXT("LS_QianJun_Original")) Main = It->GetSequencePlayer();
            else if (Name == TEXT("LS_LevelMMD_Audio")) Audio = It->GetSequencePlayer();
            else if (Name == TEXT("LS_FukaSourceTime")) Character = It->GetSequencePlayer();
            else if (Name == TEXT("LS_CharacterPointLightsOnly")) PointLights = It->GetSequencePlayer();
        }
        if (!Main || !Audio || !Character || !PointLights) return;
        const bool StartHDR = FParse::Param(FCommandLine::Get(), TEXT("OriginalHDRExtreme"));
        const bool ForceLDRGrade = FParse::Param(FCommandLine::Get(), TEXT("OriginalLDRGrade"));
        GradeOnlyHDR = !StartHDR && !ForceLDRGrade;
        HasExposureOverride = FParse::Value(FCommandLine::Get(), TEXT("OriginalGradeEV="), ExposureOverride);
        HasBloomOverride = FParse::Value(FCommandLine::Get(), TEXT("OriginalGradeBloom="), BloomOverride);
        ApplySourceDisplayProfile(StartHDR || GradeOnlyHDR, StartHDR);
        // Grade-only keeps the SDR display/output path, so the sample is written as PNG instead of EXR.
        if (GradeOnlyHDR) SourceHDR = false;
        if (CaptureVerification && GEngine)
        {
            GEngine->Exec(World,TEXT("DisableAllScreenMessages"));
            if (StartHDR || GradeOnlyHDR)
            {
                // The source Extreme entry uses 100%. Ignore desktop DPI for the 3840 x 2160 comparison.
                GEngine->Exec(World,TEXT("r.ScreenPercentage 100"));
                GEngine->Exec(World,TEXT("r.SecondaryScreenPercentage.GameViewport 100"));
            }
        }
        // The original UiManager's playback entry jumps to zero, plays the master, then calls SyncAudioTime(true).
        Main->SetPlaybackPosition(FMovieSceneSequencePlaybackParams(0.f, EUpdatePositionMethod::Jump));
        Main->Play();
        Character->SetPlaybackPosition(FMovieSceneSequencePlaybackParams(0.f, EUpdatePositionMethod::Jump));
        Character->Play();
        PointLights->SetPlaybackPosition(FMovieSceneSequencePlaybackParams(0.f, EUpdatePositionMethod::Jump));
        PointLights->Play();
        Audio->SetPlaybackPosition(FMovieSceneSequencePlaybackParams(0.f, EUpdatePositionMethod::Jump));
        Audio->Play();
        AudioMarkerWorld = World->GetAudioTimeSeconds();
        AudioMarkerSequence = Main->GetCurrentTime().AsSeconds();
        Started = true;
        if (APlayerController* PC = World->GetFirstPlayerController())
        {
            if (APawn* Pawn = PC->GetPawn())
            {
                Pawn->SetActorHiddenInGame(true);
                Pawn->SetActorEnableCollision(false);
            }
        }
        UE_LOG(LogOriginalPerformance, Display, TEXT("QianJun, original audio, Fuka and original point-light tracks started in %s"), *World->GetPathName());
    }
    if (APlayerController* Controller = World->GetFirstPlayerController())
    {
        if (APawn* Pawn = Controller->GetPawn())
        {
            if (!Pawn->IsHidden())
            {
                Pawn->SetActorHiddenInGame(true);
                Pawn->SetActorEnableCollision(false);
            }
        }
        if (Controller->WasInputKeyJustPressed(EKeys::Eight))
        {
            const auto* RayTracing = IConsoleManager::Get().FindConsoleVariable(TEXT("r.RayTracing"));
            if (RayTracing && RayTracing->GetInt())
                ApplySourceDisplayProfile(!SourceHDR, true);
        }
    }

    static constexpr double Times[]{28.30, 34.40, 51.96, 193.05};
    if (CaptureVerification && HoldStage == 2)
    {
        if (FScreenshotRequest::IsScreenshotRequested())
            return;
        HoldStage = 0;
        ++NextSample;
        Main->Play();
        Character->Play();
        PointLights->Play();
        if (!FApp::UseFixedTimeStep())
        {
            Audio->SetPlaybackPosition(FMovieSceneSequencePlaybackParams(static_cast<float>(HeldSampleSeconds), EUpdatePositionMethod::Jump));
            Audio->Play();
        }
        AudioMarkerWorld = World->GetAudioTimeSeconds();
        AudioMarkerSequence = Main->GetCurrentTime().AsSeconds();
    }
    else if (CaptureVerification && HoldStage == 1)
    {
        const double SampleTime = HeldSampleSeconds;
        const double CharTarget = FMath::Max(0.0, SampleTime + double(CharOffsetSeconds));
        Main->SetPlaybackPosition(FMovieSceneSequencePlaybackParams(static_cast<float>(SampleTime), EUpdatePositionMethod::Jump));
        Character->SetPlaybackPosition(FMovieSceneSequencePlaybackParams(static_cast<float>(CharTarget), EUpdatePositionMethod::Jump));
        PointLights->SetPlaybackPosition(FMovieSceneSequencePlaybackParams(static_cast<float>(SampleTime), EUpdatePositionMethod::Jump));
        if (SourcePost)
        {
            const FFrameTime At = Main->GetCurrentTime().ConvertTo(FFrameRate(24000,1));
            const float Opacity = OriginalScreenOpacity(At);
            SourcePost->Settings.bOverride_ColorGain = true;
            const float SdrGain = GradeOnlyHDR ? 0.96f : 1.f;
            SourcePost->Settings.ColorGain = FVector4(SdrGain, SdrGain, SdrGain, 1.f-Opacity);
        }
        if (auto* LC = World->GetSubsystem<UOriginalLightControlWorld>())
            LC->EvaluateMaster();

        const double Seconds = Main->GetCurrentTime().AsSeconds();
        const FString Dir = FPaths::ProjectSavedDir() / (SourceHDR ? TEXT("CMD003-HDR") : TEXT("CMD002-D3D12"));
        IFileManager::Get().MakeDirectory(*Dir, true);
        FViewport* Viewport = World->GetGameViewport() ? World->GetGameViewport()->Viewport : nullptr;
        const bool NativeHDR = Viewport && Viewport->GetSceneHDREnabled();
        const FString Path = FPaths::ConvertRelativePathToFull(Dir / FString::Printf(TEXT("LevelMMD-%d.%s"),NextSample,NativeHDR ? TEXT("exr") : TEXT("png")));
        UE_LOG(LogOriginalPerformance, Display, TEXT("Display sample %d profileHDR %d nativeHDR %d outputFormat %d gamut %d size %s"),
            NextSample,SourceHDR,NativeHDR,Viewport ? int(Viewport->GetDisplayOutputFormat()) : -1,
            Viewport ? int(Viewport->GetDisplayColorGamut()) : -1,Viewport ? *Viewport->GetSizeXY().ToString() : TEXT("none"));
        if (SourcePost)
            UE_LOG(LogOriginalPerformance, Display, TEXT("SourcePost sample %d volume %s blendCount %d colorGainW %.9f indirectOverride %d"),
                  NextSample,*SourcePost->GetName(),SourcePost->Settings.WeightedBlendables.Array.Num(),
                  double(SourcePost->Settings.ColorGain.W),int(SourcePost->Settings.bOverride_IndirectLightingColor));
        UCineCameraComponent* Camera = Cast<UCineCameraComponent>(Main->GetActiveCameraComponent());
        const FString CameraName = Camera ? Camera->GetOwner()->GetName() : TEXT("unresolved");
        const FString Location = Camera ? Camera->GetComponentLocation().ToString() : TEXT("unresolved");
        UE_LOG(LogOriginalPerformance, Display, TEXT("Sample %d requested %.4f master %.8f audio %.8f character %.8f camera %s location %s focal %.6f"),NextSample,Times[NextSample],Seconds,Audio->GetCurrentTime().AsSeconds(),Character->GetCurrentTime().AsSeconds(),*CameraName,*Location,Camera ? Camera->CurrentFocalLength : 0.f);
        if (Camera)
            UE_LOG(LogOriginalPerformance, Display, TEXT("Optics %d horizontal_fov %.7f filmback %.5f %.5f"),NextSample,Camera->GetHorizontalFieldOfView(),Camera->Filmback.SensorWidth,Camera->Filmback.SensorHeight);
        for (TActorIterator<APointLight> It(World); It; ++It)
        {
            if (It->GetFName()!=TEXT("PointLight2_5") && It->GetFName()!=TEXT("PointLight3")) continue;
            if (auto* Light=Cast<UPointLightComponent>(It->GetLightComponent()))
                UE_LOG(LogOriginalPerformance, Display, TEXT("PointLight %d %s intensity %.7f rgb %s time %.8f"),NextSample,*It->GetName(),Light->Intensity,*Light->LightColor.ToString(),PointLights->GetCurrentTime().AsSeconds());
        }
        for (TObjectIterator<UAudioComponent> It; It; ++It)
        {
            if (It->GetWorld()==World && It->Sound && It->Sound->GetFName()==TEXT("SoundA_Addiction_full"))
                UE_LOG(LogOriginalPerformance, Display, TEXT("Audio component %d playing %d source %s"),NextSample,It->IsPlaying(),*It->Sound->GetPathName());
        }
        FScreenshotRequest::RequestScreenshot(Path,false,false,NativeHDR);
        if (Audio->IsPlaying()) Audio->Pause();
        HoldStage = 2;
        return;
    }

    const double Seconds = Main->GetCurrentTime().AsSeconds();
    if (CaptureVerification && FParse::Param(FCommandLine::Get(), TEXT("OriginalQuickCapture")))
    {
        static int32 QuickWaitTicks = 0;
        static int32 LastQuickSample = -1;
        static bool bShadersFlushed = false;
        if (NextSample != LastQuickSample)
        {
            LastQuickSample = NextSample;
            QuickWaitTicks = 0;
        }
        ++QuickWaitTicks;
#if WITH_EDITOR
        if (!bShadersFlushed && GShaderCompilingManager)
        {
            GShaderCompilingManager->FinishAllCompilation();
            bShadersFlushed = true;
        }
#endif
        if (HoldStage == 0 && NextSample < UE_ARRAY_COUNT(Times) && Seconds < Times[NextSample] - 0.20 && QuickWaitTicks >= 8)
        {
            const double JumpTarget = Times[NextSample] - 0.12;
            const double CharTarget = FMath::Max(0.0, JumpTarget + double(CharOffsetSeconds));
            Main->SetPlaybackPosition(FMovieSceneSequencePlaybackParams(static_cast<float>(JumpTarget), EUpdatePositionMethod::Jump));
            Character->SetPlaybackPosition(FMovieSceneSequencePlaybackParams(static_cast<float>(CharTarget), EUpdatePositionMethod::Jump));
            PointLights->SetPlaybackPosition(FMovieSceneSequencePlaybackParams(static_cast<float>(JumpTarget), EUpdatePositionMethod::Jump));
            if (!FApp::UseFixedTimeStep())
            {
                Audio->SetPlaybackPosition(FMovieSceneSequencePlaybackParams(static_cast<float>(JumpTarget), EUpdatePositionMethod::Jump));
                Audio->Play();
                AudioMarkerWorld = World->GetAudioTimeSeconds();
                AudioMarkerSequence = JumpTarget;
            }
            return;
        }
        if (HoldStage == 0 && NextSample >= UE_ARRAY_COUNT(Times) && !FScreenshotRequest::IsScreenshotRequested() && QuickWaitTicks >= 5)
        {
            FPlatformMisc::RequestExit(false);
            return;
        }
    }
    if (CaptureVerification && NextSample < UE_ARRAY_COUNT(Times) && Seconds >= Times[NextSample])
    {
        HeldSampleSeconds = Times[NextSample];
        const double CharTarget = FMath::Max(0.0, HeldSampleSeconds + double(CharOffsetSeconds));
        Main->SetPlaybackPosition(FMovieSceneSequencePlaybackParams(static_cast<float>(HeldSampleSeconds), EUpdatePositionMethod::Jump));
        Main->Pause();
        Character->SetPlaybackPosition(FMovieSceneSequencePlaybackParams(static_cast<float>(CharTarget), EUpdatePositionMethod::Jump));
        Character->Pause();
        PointLights->SetPlaybackPosition(FMovieSceneSequencePlaybackParams(static_cast<float>(HeldSampleSeconds), EUpdatePositionMethod::Jump));
        PointLights->Pause();
        if (SourcePost)
        {
            const FFrameTime At = Main->GetCurrentTime().ConvertTo(FFrameRate(24000,1));
            const float Opacity = OriginalScreenOpacity(At);
            SourcePost->Settings.bOverride_ColorGain = true;
            const float SdrGain = GradeOnlyHDR ? 0.96f : 1.f;
            SourcePost->Settings.ColorGain = FVector4(SdrGain, SdrGain, SdrGain, 1.f-Opacity);
        }
        if (auto* LC = World->GetSubsystem<UOriginalLightControlWorld>())
            LC->EvaluateMaster();
        HoldStage = 1;
        return;
    }

    if (SourcePost)
    {
        const FFrameTime At = Main->GetCurrentTime().ConvertTo(FFrameRate(24000,1));
        const float Opacity = OriginalScreenOpacity(At);
        SourcePost->Settings.bOverride_ColorGain = true;
        const float SdrGain = GradeOnlyHDR ? 0.96f : 1.f;
        SourcePost->Settings.ColorGain = FVector4(SdrGain, SdrGain, SdrGain, 1.f-Opacity);
    }
    if (Main->IsPlaying())
    {
        if (!Character->IsPlaying()) Character->Play();
        if (!PointLights->IsPlaying()) PointLights->Play();
        // Use the original display-sequence time on the recovered character track, including seeks.
        const double TargetCharSeconds = FMath::Max(0.0, Seconds + double(CharOffsetSeconds));
        const double CharacterSeconds = Character->GetCurrentTime().AsSeconds();
        if (!FMath::IsNearlyEqual(CharacterSeconds, TargetCharSeconds, 1./24000.))
            Character->SetPlaybackPosition(FMovieSceneSequencePlaybackParams(static_cast<float>(TargetCharSeconds), EUpdatePositionMethod::Jump));
        if (!FMath::IsNearlyEqual(PointLights->GetCurrentTime().AsSeconds(), Seconds, 1./24000.))
            PointLights->SetPlaybackPosition(FMovieSceneSequencePlaybackParams(static_cast<float>(Seconds), EUpdatePositionMethod::Jump));
        if (!FApp::UseFixedTimeStep())
        {
            const double ElapsedAudio = World->GetAudioTimeSeconds() - AudioMarkerWorld;
            // Original SyncAudioTime Kismet compares audio and sequence elapsed time at 0.1 s tolerance.
            if (!Audio->IsPlaying() || !FMath::IsNearlyEqual(ElapsedAudio, Seconds - AudioMarkerSequence, .1))
            {
                Audio->SetPlaybackPosition(FMovieSceneSequencePlaybackParams(static_cast<float>(Seconds), EUpdatePositionMethod::Jump));
                Audio->Play();
                AudioMarkerWorld = World->GetAudioTimeSeconds();
                AudioMarkerSequence = Seconds;
            }
        }
    }
    else
    {
        if (Audio->IsPlaying()) Audio->Pause();
        if (Character->IsPlaying()) Character->Pause();
        if (PointLights->IsPlaying()) PointLights->Pause();
    }
    if (!CaptureVerification) return;
    if (NextSample == UE_ARRAY_COUNT(Times) && !Main->IsPlaying() && Seconds >= Main->GetEndTime().AsSeconds() - 1. / 24000.)
    {
        const double RealTime = World->GetRealTimeSeconds();
        if (CaptureEndedAt < 0.)
        {
            CaptureEndedAt = RealTime;
            UE_LOG(LogOriginalPerformance, Display, TEXT("Playback reached source end %.8f audio %.8f playing %d"), Seconds, Audio->GetCurrentTime().AsSeconds(), Audio->IsPlaying());
        }
        if (RealTime - CaptureEndedAt >= 2.)
            FPlatformMisc::RequestExit(false);
    }
}