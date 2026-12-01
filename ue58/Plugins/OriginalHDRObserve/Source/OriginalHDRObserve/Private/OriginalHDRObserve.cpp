#include "CoreMinimal.h"
#include "Framework/Application/SlateApplication.h"
#include "Rendering/SlateRenderer.h"
#include "Slate/SlateViewportProvider.h"
#include "Engine/GameViewportClient.h"
#include "Widgets/SWindow.h"
#include "EngineUtils.h"
#include "Engine/PostProcessVolume.h"
#include "Materials/MaterialParameterCollection.h"
#include "Materials/MaterialParameterCollectionInstance.h"
#include "LevelSequence.h"
#include "LevelSequenceActor.h"
#include "LevelSequencePlayer.h"
#include "Misc/FileHelper.h"
#include "Modules/ModuleManager.h"
#include "PostProcess/PostProcessMaterialInputs.h"
#include "RenderGraphUtils.h"
#include "RHIGPUReadback.h"
#include "SceneInterface.h"
#include "SceneManagement.h"
#include "SceneViewExtension.h"
#include "ScreenPass.h"
#include "UnrealClient.h"

class FHDRTextureObserver : public FSceneViewExtensionBase {
    TArray<float> Times;
    FString Dir;
    bool ExitOnCompletion=false,Observe=false;
    int32 Index=0;
    const FSceneViewFamily* Family=nullptr;
    double Seconds=-1;
    float StateExposure=0;
    int32 Pending=-1,PendingDevice=0,PendingGamut=0;
    double PendingSeconds=0;float PendingExposure=0;
    const SWindow* GameWindow=nullptr;
    FDelegateHandle PresentHandle;
    bool RemovePost=false,Removed=false,Trace=false;
    TWeakObjectPtr<UMaterialParameterCollection> Params;
    FString SceneSettings;
    void Save(FRDGBuilder& Graph,const TCHAR* Stage,FRDGTextureRef Texture,FIntRect Rect,bool Present=false) {
        if((!Observe&&!Present)||!Texture)return;
        const auto Storage=Texture->Desc;
        const EPixelFormat Format=Storage.Format;
        const uint32 Bpp=GPixelFormats[Format].BlockBytes;
        if(GPixelFormats[Format].BlockSizeX!=1 || Storage.NumSamples!=1 || !Bpp)return;
        Rect.Clip(FIntRect(FIntPoint::ZeroValue,Storage.Extent));
        if(Rect.Area()<=0)return;
        const FString Name=Dir/FString::Printf(TEXT("frame-%02d-%s"),Present?Pending:Index,Stage);
        int32 Device=Present?PendingDevice:(int32)Family->RenderTarget->GetDisplayOutputFormat();
        int32 Gamut=Present?PendingGamut:(int32)Family->RenderTarget->GetDisplayColorGamut();
        const FString Metadata=FString::Printf(TEXT("stage=%s\ntexture=%s\nsequence=%.9f\nformat=%s\nformat_enum=%d\nbytes_per_pixel=%u\nextent=%dx%d\nrect=%d,%d,%d,%d\nview_state_pre_exposure=%.12g\noutput_device=%d\noutput_gamut=%d\n"),Stage,Texture->Name,Present?PendingSeconds:Seconds,GPixelFormats[Format].Name,(int32)Format,Bpp,Storage.Extent.X,Storage.Extent.Y,Rect.Min.X,Rect.Min.Y,Rect.Max.X,Rect.Max.Y,Present?PendingExposure:StateExposure,Device,Gamut);
        AddReadbackTexturePass(Graph,RDG_EVENT_NAME("OriginalHDRObserve.%s",Stage),Texture,[Texture,Rect,Name,Bpp,Metadata](FRHICommandListImmediate& Cmd) {
            FRHIGPUTextureReadback Readback(TEXT("OriginalHDR.Native"));
            Readback.EnqueueCopy(Cmd,Texture->GetRHI(),FResolveRect(Rect.Min.X,Rect.Min.Y,Rect.Max.X,Rect.Max.Y));
            Cmd.BlockUntilGPUIdle();
            int32 Pitch=0,Height=0;const auto* Raw=(const uint8*)Readback.Lock(Pitch,&Height);
            check(Raw && Pitch>=Rect.Width() && Height>=Rect.Height());
            TUniquePtr<FArchive> File(IFileManager::Get().CreateFileWriter(*(Name+TEXT(".raw"))));
            if(File) {
                for(int32 Y=0;Y<Rect.Height();Y++)
                    File->Serialize((void*)(Raw+int64(Y)*Pitch*Bpp),int64(Rect.Width())*Bpp);
                File->Close();
            }
            Readback.Unlock();
            FFileHelper::SaveStringToFile(Metadata,*(Name+TEXT(".txt")));
            UE_LOG(LogTemp,Display,TEXT("OriginalHDRObserve wrote %s %dx%d"),*Name,Rect.Width(),Rect.Height());
        });
    }
public:
    FHDRTextureObserver(const FAutoRegister& R):FSceneViewExtensionBase(R) {
        FString Arg;if(!FParse::Value(FCommandLine::Get(),TEXT("OriginalHDRObserveTimes="),Arg,false))return;
        TArray<FString> Parts;Arg.ParseIntoArray(Parts,TEXT(","));for(auto& P:Parts)Times.Add(FCString::Atof(*P));Times.Sort();
        Dir=FPaths::ProjectSavedDir()/TEXT("OriginalHDRObserve");FParse::Value(FCommandLine::Get(),TEXT("OriginalHDRObserveDir="),Dir);
        IFileManager::Get().MakeDirectory(*Dir,true);
        RemovePost=FParse::Param(FCommandLine::Get(),TEXT("OriginalHDROmitMPost"));
        Trace=RemovePost || FParse::Param(FCommandLine::Get(),TEXT("OriginalHDRTracePost"));
        ExitOnCompletion=FParse::Param(FCommandLine::Get(),TEXT("OriginalHDRObserveExit"));
    }
    void InstallSlate() {
        if(FSlateApplication::IsInitialized())
            PresentHandle=FSlateApplication::Get().GetRenderer()->OnBackBufferReadyToPresent().AddRaw(this,&FHDRTextureObserver::OnPresent);
    }
    void RemoveSlate(){
        if(PresentHandle.IsValid()&&FSlateApplication::IsInitialized())
            FSlateApplication::Get().GetRenderer()->OnBackBufferReadyToPresent().Remove(PresentHandle);
    }
    void OnPresent(SWindow& Window,ISlateViewportProvider& Provider) {
        if(Pending<0 || &Window!=GameWindow)return;
        FRHITexture* Back=Provider.GetBackBufferResource();
        if(!Back)return;
        FRDGBuilder Graph(FRHICommandListImmediate::Get());
        auto* Texture=Graph.RegisterExternalTexture(CreateRenderTarget(Back,TEXT("Slate.BackBufferReadyToPresent")));
        Save(Graph,TEXT("present-backbuffer"),Texture,FIntRect(FIntPoint::ZeroValue,Texture->Desc.Extent),true);
        Graph.SetTextureAccessFinal(Texture,ERHIAccess::Present);
        Graph.Execute();
        Pending=-1;
        if(ExitOnCompletion&&Index==Times.Num())
            AsyncTask(ENamedThreads::GameThread,[]{FPlatformMisc::RequestExit(false);});
    }
    void SetupViewFamily(FSceneViewFamily&)override{}
    void SetupView(FSceneViewFamily&,FSceneView&)override{}
    void BeginRenderViewFamily(FSceneViewFamily& F)override {
        if(Times.IsEmpty()||!F.Scene)return;
        auto* W=F.Scene->GetWorld();
        if(!W||!W->IsGameWorld()||W->GetOutermost()->GetName()!=TEXT("/Game/OriginalPort/Stage/Level_MMD/Level_MMD") || F.Views.Num()!=1 || F.Views[0]->bIsSceneCapture)return;
        for(TActorIterator<ALevelSequenceActor> It(W);It;++It) {
            if(!It->GetSequence()||It->GetSequence()->GetFName()!=TEXT("LS_QianJun_Original")||!It->GetSequencePlayer())continue;
            const double Time=It->GetSequencePlayer()->GetCurrentTime().AsSeconds();
            FString Settings;
            if(Trace) {
                if(!Params.IsValid()) Params=LoadObject<UMaterialParameterCollection>(nullptr,TEXT("/Game/OriginalPort/Profile_HDRControll.Profile_HDRControll"));
                if(Params.IsValid()) {
                    auto* I=W->GetParameterCollectionInstance(Params.Get());
                    float Scalar=0;FLinearColor Vector;
                    bool HasS=I->GetScalarParameterValue(TEXT("BlackScreen"),Scalar);
                    bool HasV=I->GetVectorParameterValue(TEXT("BlackScreen"),Vector);
                    Settings=FString::Printf(TEXT("BlackScreenScalarValid=%d scalar=%.9g vectorValid=%d vector=%s\n"),HasS,Scalar,HasV,HasV?*Vector.ToString():TEXT("-"));
                }
                for(TActorIterator<APostProcessVolume> P(W);P;++P) {
                    auto& A=P->Settings.WeightedBlendables.Array;
                    if(RemovePost && !Removed && P->GetFName()==TEXT("PostProcessVolume_2")) {
                        int32 Num=A.RemoveAll([](const FWeightedBlendable& B){return B.Object && B.Object->GetPathName()==TEXT("/Game/OriginalPort/Environment/Material/M_Post_Inst.M_Post_Inst");});
                        if(Num){Removed=true;UE_LOG(LogTemp,Display,TEXT("OriginalHDRObserve in-memory exact M_Post_Inst removals=%d"),Num);}
                    }
                    for(auto& B:A) if(B.Object)Settings+=FString::Printf(TEXT("volume=%s weight=%.9g blendable=%s\n"),*P->GetName(),B.Weight,*B.Object->GetPathName());
                }
            }
            const SWindow* Window=W->GetGameViewport()?W->GetGameViewport()->GetWindow().Get():nullptr;
            ENQUEUE_RENDER_COMMAND(OriginalHDRTime)([this,Time,Window,Settings=MoveTemp(Settings)](FRHICommandListImmediate&){Seconds=Time;GameWindow=Window;SceneSettings=Settings;});break;
        }
    }
    void PreRenderViewFamily_RenderThread(FRDGBuilder&,FSceneViewFamily& F)override {
        Observe=Index<Times.Num() && Seconds>=Times[Index] && F.Views.Num()==1 && !F.Views[0]->bIsSceneCapture;
        if(Observe){Family=&F;StateExposure=F.Views[0]->State?F.Views[0]->State->GetPreExposure():0;}
    }
    void SubscribeToPostProcessingPass(EPostProcessingPass P,const FSceneView&,FPostProcessingPassDelegateArray& C,bool) override {
        if(!Observe)return;
        const TCHAR* Name=nullptr;
        if(P==EPostProcessingPass::BeforeDOF)Name=TEXT("scene-before-dof");
        if(P==EPostProcessingPass::MotionBlur)Name=TEXT("scene-before-bloom");
        if(P==EPostProcessingPass::Tonemap)Name=TEXT("after-tonemap");
        if(Trace && P==EPostProcessingPass::FXAA)Name=TEXT("after-fxaa-before-late-post");
        if(Trace && P==EPostProcessingPass::SMAA)Name=TEXT("after-smaa");
        if(!Name)return;
        C.Add(FPostProcessingPassDelegate::CreateLambda([this,Name](FRDGBuilder& Graph,const FSceneView&,const FPostProcessMaterialInputs& I){
            const auto S=I.GetInput(EPostProcessMaterialInput::SceneColor);
            if(S.IsValid()) Save(Graph,Name,S.TextureSRV->Desc.Texture,S.ViewRect);
            return I.ReturnUntouchedSceneColorForPostProcessing(Graph);
        }));
    }
    void PostRenderViewFamily_RenderThread(FRDGBuilder& Graph,FSceneViewFamily& F)override {
        if(!Observe || &F!=Family || !F.RenderTarget)return;
        auto* Tex=F.RenderTarget->GetRenderTargetTexture(Graph);
        if(Tex)Save(Graph,TEXT("family-output"),Tex,FIntRect(FIntPoint::ZeroValue,Tex->Desc.Extent));
        if(Trace) FFileHelper::SaveStringToFile(SceneSettings,*(Dir/FString::Printf(TEXT("frame-%02d-objects.txt"),Index)));
        Pending=Index;PendingSeconds=Seconds;PendingExposure=StateExposure;
        PendingDevice=(int32)F.RenderTarget->GetDisplayOutputFormat();PendingGamut=(int32)F.RenderTarget->GetDisplayColorGamut();
        ++Index;Observe=false;
    }
};
class FOriginalHDRObserveModule : public IModuleInterface {
    TSharedPtr<FHDRTextureObserver,ESPMode::ThreadSafe> Observer;
public:
    void StartupModule()override {
        if(!IsRunningCommandlet()&&FParse::Value(FCommandLine::Get(),TEXT("OriginalHDRObserveTimes="),TestArg,false))
            {Observer=FSceneViewExtensions::NewExtension<FHDRTextureObserver>();Observer->InstallSlate();}
    }
    void ShutdownModule()override{if(Observer)Observer->RemoveSlate();Observer.Reset();}
private:FString TestArg;
};
IMPLEMENT_MODULE(FOriginalHDRObserveModule,OriginalHDRObserve)
