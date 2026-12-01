#include "Modules/ModuleManager.h"
#include "DeferredShadingRenderer.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Misc/CoreDelegates.h"
#include "SceneInterface.h"
#include "SceneViewExtension.h"

DEFINE_LOG_CATEGORY_STATIC(LogOriginalPXScene, Log, All);

class FOriginalPXSceneView final : public FSceneViewExtensionBase
{
public:
    explicit FOriginalPXSceneView(const FAutoRegister& Registration)
        : FSceneViewExtensionBase(Registration)
    {
    }

    void SetupView(FSceneViewFamily& Family, FSceneView& View) override
    {
        if (!Family.Scene || !Family.EngineShowFlags.Game || View.bIsSceneCapture)
        {
            return;
        }
        const UWorld* World = Family.Scene->GetWorld();
        if (!World || !World->IsGameWorld() || World->GetOutermost()->GetName() != TEXT("/Game/OriginalPort/Stage/Level_MMD/Level_MMD"))
        {
            return;
        }
        auto& Method = View.FinalPostProcessSettings.DynamicGlobalIlluminationMethod;
        if (Method != EDynamicGlobalIlluminationMethod::None && Method != EDynamicGlobalIlluminationMethod::Plugin)
        {
            return;
        }
        if (!bReported)
        {
            UE_LOG(LogOriginalPXScene, Display, TEXT("Level_MMD enables the original PX acceleration-structure provider. Previous GI method %d."), int32(Method));
            bReported = true;
        }
        Method = EDynamicGlobalIlluminationMethod::Plugin;
    }

private:
    bool bReported = false;
};

class FOriginalPXSceneModule final : public IModuleInterface
{
public:
    void StartupModule() override
    {
#if RHI_RAYTRACING
        PostInitHandle = FCoreDelegates::OnPostEngineInit.AddRaw(this, &FOriginalPXSceneModule::Install);
        SceneDemandHandle = FGlobalIlluminationPluginDelegates::AnyRayTracingPassEnabled().AddRaw(this, &FOriginalPXSceneModule::RequestScene);
#endif
    }

    void ShutdownModule() override
    {
#if RHI_RAYTRACING
        if (SceneDemandHandle.IsValid())
        {
            FGlobalIlluminationPluginDelegates::AnyRayTracingPassEnabled().Remove(SceneDemandHandle);
        }
        FCoreDelegates::OnPostEngineInit.Remove(PostInitHandle);
        ViewExtension.Reset();
#endif
    }

private:
    void Install()
    {
        ViewExtension = FSceneViewExtensions::NewExtension<FOriginalPXSceneView>();
    }

    void RequestScene(bool& AnyRayTracingPass)
    {
        AnyRayTracingPass = true;
    }

    FDelegateHandle PostInitHandle;
    FDelegateHandle SceneDemandHandle;
    TSharedPtr<FOriginalPXSceneView, ESPMode::ThreadSafe> ViewExtension;
};
IMPLEMENT_MODULE(FOriginalPXSceneModule, OriginalPXScene)
