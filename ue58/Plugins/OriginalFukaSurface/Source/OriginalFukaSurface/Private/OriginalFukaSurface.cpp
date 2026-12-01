#include "CachedGeometry.h"
#include "CommonRenderResources.h"
#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Materials/MaterialInterface.h"
#include "Components/SpotLightComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Animation/SkeletalMeshActor.h"
#include "Components/SkeletalMeshComponent.h"
#include "EngineUtils.h"
#include "GlobalShader.h"
#include "Interfaces/IPluginManager.h"
#include "LevelSequence.h"
#include "LevelSequenceActor.h"
#include "LevelSequencePlayer.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "PipelineStateCache.h"
#include "PixelShaderUtils.h"
#include "PostProcess/PostProcessInputs.h"
#include "PostProcess/PostProcessMaterialInputs.h"
#include "PrimitiveSceneInfo.h"
#include "RenderGraphUtils.h"
#include "SceneInterface.h"
#include "FXRenderingUtils.h"
#include "SceneViewExtension.h"
#include "ShaderParameterStruct.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "SkeletalMeshSceneProxy.h"

class FFukaSurfaceVS : public FGlobalShader {
    DECLARE_GLOBAL_SHADER(FFukaSurfaceVS);
    SHADER_USE_PARAMETER_STRUCT(FFukaSurfaceVS,FGlobalShader);
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters,)
        SHADER_PARAMETER_SRV(Buffer<float>,Positions)
        SHADER_PARAMETER_SRV(Buffer<uint>,Indices)
        SHADER_PARAMETER_SRV(Buffer<float2>,UVs)
        SHADER_PARAMETER(uint32,FirstIndex)
        SHADER_PARAMETER(uint32,UVCount)
        SHADER_PARAMETER(FMatrix44f,LocalToTranslatedWorld)
        SHADER_PARAMETER(FMatrix44f,TranslatedWorldToClip)
    END_SHADER_PARAMETER_STRUCT()
};
class FFukaSurfacePS : public FGlobalShader {
    DECLARE_GLOBAL_SHADER(FFukaSurfacePS);
    SHADER_USE_PARAMETER_STRUCT(FFukaSurfacePS,FGlobalShader);
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters,)
        SHADER_PARAMETER_TEXTURE(Texture2D,FaceAlbedo)
        SHADER_PARAMETER_SAMPLER(SamplerState,SurfaceSampler)
        SHADER_PARAMETER(float,MaterialMipBias)
    END_SHADER_PARAMETER_STRUCT()
};
IMPLEMENT_GLOBAL_SHADER(FFukaSurfaceVS,"/FukaSurface/FukaSurface.usf","MainVS",SF_Vertex);
IMPLEMENT_GLOBAL_SHADER(FFukaSurfacePS,"/FukaSurface/FukaSurface.usf","MainPS",SF_Pixel);
BEGIN_SHADER_PARAMETER_STRUCT(FFukaSurfacePass,)
    SHADER_PARAMETER_STRUCT_INCLUDE(FFukaSurfaceVS::FParameters,VS)
    SHADER_PARAMETER_STRUCT_INCLUDE(FFukaSurfacePS::FParameters,PS)
    RENDER_TARGET_BINDING_SLOTS()
END_SHADER_PARAMETER_STRUCT()

#include "G379Depth.inl"
#include "G954Surface.inl"
#include "FukaReplay.inl"

struct FSurfaceFrame {
    TArray<FPrimitiveComponentId> Primitives;
    // Names of the entries above, so the render thread can report which instance is missing.
    TArray<FString> PrimitiveNames;
    // Slot material names per replayable instance, in section order. Read here because the render
    // thread only sees the material render proxies.
    TArray<TArray<FString>> PrimitiveMaterials;
    // Every actor in the level that owns a skeletal mesh component, so a scan that finds a single
    // Fuka instance can be shown to have looked at the whole level.
    TArray<FString> SkeletalActors;
    // One line per candidate actor, built on the game thread where visibility flags are final.
    TArray<FString> ActorLines;
    int32 Scanned=0;
    double Seconds=-1;
    FString Lights;
};
class FFukaSurfaceView final : public FSceneViewExtensionBase {
    TArray<float> Times;
    FString Output;
    FSurfaceFrame RenderFrame;
    TArray64<uint8> DDS;
    FTextureRHIRef Albedo;
    FSamplerStateRHIRef Sampler;
    int32 Next=0;
    bool ExitAtEnd=false;
    FG379Depth NativeDepth;
    FG954Surface NativeSurface;
    FFukaReplay Replay;
    bool WarnedGeometry=false;
    bool bHolding=false;
    int32 HoldFrame=0;
    int32 HoldLeft=0;
    int32 HoldLimit=-1;
    bool bDiag=false;
    bool bDepthCompare=true;
    // -OriginalFukaReplay=0 removes the captured-draw composite layer so the engine's own base pass,
    // and therefore whatever material the character slots resolve to, decides the appearance.
    bool bReplayLayer=true;
    // -OriginalMuteSlots=<list>: hide sections on the stock component so the geometry behind them can be
    // judged, and skip the same sections in the replay so it does not paint them back.
    TArray<bool> MutedSlots;
    TSet<FString> MuteApplied;
    int32 MuteTicks=0;
    // -FukaSurfaceSlotActors=<file>: per instance/slot actor, section, material and coverage report.
    FString SlotActorsPath;
    // Filled in PrePostProcessPass, consumed by the post processing callback below so the
    // composite is part of the image the viewport presents instead of a discarded scene colour write.
    FRDGTextureRef PendingComposite=nullptr;
    FIntRect PendingRect;
public:
    FFukaSurfaceView(const FAutoRegister& Reg):FSceneViewExtensionBase(Reg) {
        FString Arg;
        if(!FParse::Value(FCommandLine::Get(),TEXT("FukaSurfaceTimes="),Arg,false)) return;
        TArray<FString> Strings;Arg.ParseIntoArray(Strings,TEXT(","));
        for(const FString& Value:Strings) Times.Add(FCString::Atof(*Value));
        Times.Sort();
        Output=FPaths::ProjectSavedDir()/TEXT("FukaSurface");
        FParse::Value(FCommandLine::Get(),TEXT("FukaSurfaceDir="),Output);
        IFileManager::Get().MakeDirectory(*Output,true);
        ExitAtEnd=FParse::Param(FCommandLine::Get(),TEXT("FukaSurfaceExit"));
        bDiag=FParse::Param(FCommandLine::Get(),TEXT("FukaSurfaceDiag"));
        bDepthCompare=!FParse::Param(FCommandLine::Get(),TEXT("FukaSurfaceNoDepth"));
        FParse::Value(FCommandLine::Get(),TEXT("FukaSurfaceHold="),HoldLimit);
        {
            int32 ReplayLayer=1;
            FParse::Value(FCommandLine::Get(),TEXT("OriginalFukaReplay="),ReplayLayer);
            bReplayLayer=ReplayLayer!=0;
            UE_LOG(LogTemp,Display,TEXT("FukaReplay layer %s (-OriginalFukaReplay=0 disables the captured-draw composite)"),bReplayLayer?TEXT("enabled"):TEXT("disabled"));
        }
        {
            FString MuteText;
            if(FParse::Value(FCommandLine::Get(),TEXT("OriginalMuteSlots="),MuteText,false)) {
                TArray<FString> Parts;MuteText.ParseIntoArray(Parts,TEXT(","),true);
                MutedSlots.Init(false,14);
                for(const FString& Part:Parts) {
                    const int32 Slot=FCString::Atoi(*Part);
                    if(Slot>=0 && Slot<14) MutedSlots[Slot]=true;
                }
                Replay.SetMutedSlots(MutedSlots);
                UE_LOG(LogTemp,Display,TEXT("FukaReplay mute sections %s: hidden on the stock component, skipped by the replay layer"),*MuteText);
            }
            if(FParse::Value(FCommandLine::Get(),TEXT("FukaSurfaceSlotActors="),SlotActorsPath,false))
                UE_LOG(LogTemp,Display,TEXT("FukaReplay slot actors report %s"),*SlotActorsPath);
        }
        // Which sections replay the captured G954 draw resources. The face sections are judged first
        // (lead order); every other section keeps the packaged textures until that is settled.
        {
            FString Capture;
            if(!FParse::Value(FCommandLine::Get(),TEXT("FukaSurfaceCaptureSlots="),Capture,false)) Capture=TEXT("9,11");
            TArray<FString> Parts;Capture.ParseIntoArray(Parts,TEXT(","),true);
            TArray<int32> Slots;for(const FString& Part:Parts) Slots.Add(FCString::Atoi(*Part));
            Replay.SetCaptureSlots(Slots);
            // Source offset of the forward lighting block (PS CB2) inside the captured root CBVs; the
            // fixture address is stale, so b0/b1/b2 are scanned instead of trusted.
            int32 ForwardOffset=2818048;
            FParse::Value(FCommandLine::Get(),TEXT("FukaSurfaceForwardOffset="),ForwardOffset);
            Replay.SetForwardOffset(ForwardOffset);
            UE_LOG(LogTemp,Display,TEXT("FukaReplay capture sections %s, forward block offset %d"),*Capture,ForwardOffset);
        }
        const FString File=FPaths::ProjectDir()/TEXT("Renderer/FukaForward/Textures/T_Fuka_Face_Albedo.dds");
        if(!FFileHelper::LoadFileToArray(DDS,*File)) { UE_LOG(LogTemp,Error,TEXT("FukaSurface missing source DDS"));Times.Empty(); }
    }
    bool HasMuteSlots() const { return MutedSlots.Num()>0; }
    // The mute is applied from a core ticker instead of from the view extension callback: ShowMaterialSection
    // marks the component's render state dirty, which must not happen while a view family is being built.
    // Reapplying periodically covers a component that a sequence rebind or a respawn rebuilt from scratch.
    void TickMute() {
        if(MutedSlots.Num()==0 || !GEngine) return;
        ++MuteTicks;
        UWorld* W=nullptr;
        for(const FWorldContext& Context:GEngine->GetWorldContexts())
            if(Context.WorldType==EWorldType::Game && Context.World()) { W=Context.World(); break; }
        if(!W) return;
        for(TActorIterator<AActor> It(W);It;++It) {
            if(!It->GetName().StartsWith(TEXT("SKEL_Fuka1012_003"))) continue;
            USkeletalMeshComponent* Component=It->FindComponentByClass<USkeletalMeshComponent>();
            if(!Component || !Component->GetSkeletalMeshAsset()) continue;
            const bool bFirst=!MuteApplied.Contains(It->GetName());
            if(!bFirst && MuteTicks%40!=0) continue;
            if(bFirst) MuteApplied.Add(It->GetName());
            for(int32 Slot=0;Slot<MutedSlots.Num();Slot++) {
                if(!MutedSlots[Slot]) continue;
                UMaterialInterface* Material=Component->GetMaterial(Slot);
                Component->ShowMaterialSection(Slot,Slot,false,0);
                if(bFirst) UE_LOG(LogTemp,Display,TEXT("FukaReplay mute slot %d on %s (material %s)"),Slot,*It->GetName(),Material?*Material->GetName():TEXT("none"));
            }
        }
    }
    virtual void SetupViewFamily(FSceneViewFamily&) override {}
    virtual void SetupView(FSceneViewFamily&,FSceneView&) override {}
    virtual void BeginRenderViewFamily(FSceneViewFamily& Family) override {
        if(Times.IsEmpty() || !Family.Scene) return;
        UWorld* W=Family.Scene->GetWorld();
        if(!W || !W->IsGameWorld() || W->GetOutermost()->GetName()!=TEXT("/Game/OriginalPort/Stage/Level_MMD/Level_MMD")) return;
        FSurfaceFrame Frame;
        // Every actor with a skeletal mesh component is inventoried, and a Fuka instance matches by actor
        // name or by mesh name: the migrated level spawns the character at runtime and the second (_Clip)
        // instance is only referenced by the pre-migration assets, so the scan has to show what the level
        // actually contains instead of assuming the actor class or the instance name.
        for(TActorIterator<AActor> It(W);It;++It) {
            USkeletalMeshComponent* Component=It->FindComponentByClass<USkeletalMeshComponent>();
            if(!Component) continue;
            int32 Lods=0,Sections=0;
            FString MeshName=TEXT("none");
            if(USkeletalMesh* Mesh=Component->GetSkeletalMeshAsset()) {
                MeshName=Mesh->GetName();
                if(const FSkeletalMeshRenderData* RenderData=Mesh->GetResourceForRendering()) {
                    Lods=RenderData->LODRenderData.Num();
                    if(Lods>0) Sections=RenderData->LODRenderData[0].RenderSections.Num();
                }
            }
            Frame.SkeletalActors.Add(FString::Printf(TEXT("%s mesh=%s"),*It->GetName(),*MeshName));
            const bool bFuka=It->GetName().Contains(TEXT("Fuka1012"))||MeshName.Contains(TEXT("Fuka1012"));
            if(!bFuka) continue;
            ++Frame.Scanned;
            const int32 Lod=Component->GetPredictedLODLevel();
            Frame.ActorLines.Add(FString::Printf(
                TEXT("%s mesh=%s comp=%s component=%d actorHidden=%d hiddenInGame=%d renderInMainPass=%d ownerNoSee=%d castShadow=%d lod=%d lods=%d sections=%d"),
                *It->GetName(),*MeshName,TEXT("yes"),Component->IsVisible()?1:0,It->IsHidden()?1:0,
                Component->bHiddenInGame?1:0,Component->bRenderInMainPass?1:0,Component->bOwnerNoSee?1:0,
                Component->bCastDynamicShadow?1:0,Lod,Lods,Sections));
            const bool bReplayable=It->GetName().StartsWith(TEXT("SKEL_Fuka1012_003"))||MeshName.StartsWith(TEXT("SK_Fuka1012_003"));
            if(!bReplayable) continue;
            Frame.Primitives.Add(Component->GetPrimitiveSceneId());
            Frame.PrimitiveNames.Add(It->GetName());
            TArray<FString> Materials;
            for(int32 Slot=0;Slot<Sections;Slot++) {
                UMaterialInterface* Material=Component->GetMaterial(Slot);
                Materials.Add(Material?Material->GetName():FString(TEXT("none")));
            }
            Frame.PrimitiveMaterials.Add(MoveTemp(Materials));
        }
        for(TActorIterator<ALevelSequenceActor> It(W);It;++It)
            if(It->GetSequence() && It->GetSequence()->GetFName()==TEXT("LS_QianJun_Original") && It->GetSequencePlayer())
                Frame.Seconds=It->GetSequencePlayer()->GetCurrentTime().AsSeconds();
        for(TActorIterator<AActor> It(W);It;++It) {
            if(It->GetFName()!=TEXT("Cha_Light2") && It->GetFName()!=TEXT("SpotLight_5")) continue;
            if(auto* S=It->FindComponentByClass<USpotLightComponent>())
                Frame.Lights+=FString::Printf(TEXT("%s pos=(%s) dir=(%s) intensity=%.9g rgb=(%s) channel2=%d; "),*It->GetName(),*S->GetComponentLocation().ToString(),*S->GetForwardVector().ToString(),S->Intensity,*S->GetLightColor().ToString(),S->LightingChannels.bChannel2);
        }
        // The command is ordered with rendering of this view family.
        ENQUEUE_RENDER_COMMAND(FukaFrame)([this,Frame=MoveTemp(Frame)](FRHICommandListImmediate&){RenderFrame=Frame;});
    }
    bool InitTexture(FRHICommandListImmediate& Cmd) {
        if(Albedo) return true;
        if(DDS.Num()<148 || FCStringAnsi::Strncmp((const char*)DDS.GetData(),"DDS ",4)!=0) return false;
        auto U32=[&](int Offset){uint32 Value;FMemory::Memcpy(&Value,DDS.GetData()+Offset,4);return Value;};
        uint32 W=U32(16),H=U32(12),Mips=U32(28);
        if(U32(128)!=99 || W!=4096 || H!=4096 || Mips!=13) return false;
        auto Desc=FRHITextureCreateDesc::Create2D(TEXT("OriginalFuka.FaceAlbedo"),W,H,PF_BC7).SetNumMips(Mips).SetFlags(TexCreate_ShaderResource|TexCreate_SRGB).SetInitialState(ERHIAccess::SRVMask);
        Albedo=Cmd.CreateTexture(Desc);
        int64 Offset=148;
        for(uint32 M=0;M<Mips;M++) {
            int32 Width=FMath::Max(1u,W>>M),Height=FMath::Max(1u,H>>M);
            uint32 Rows=FMath::DivideAndRoundUp(Height,4),Pitch=FMath::DivideAndRoundUp(Width,4)*16;
            check(Offset+int64(Rows)*Pitch<=DDS.Num());
            uint32 DstPitch=0;
            uint8* Dst=(uint8*)Cmd.LockTexture2D(Albedo,M,RLM_WriteOnly,DstPitch,false);
            for(uint32 Row=0;Row<Rows;Row++) FMemory::Memcpy(Dst+Row*DstPitch,DDS.GetData()+Offset+Row*Pitch,Pitch);
            Cmd.UnlockTexture2D(Albedo,M,false);
            Offset+=int64(Rows)*Pitch;
        }
        check(Offset==DDS.Num());
        DDS.Empty();
        Sampler=RHICreateSamplerState(FSamplerStateInitializerRHI(SF_AnisotropicLinear,AM_Clamp,AM_Clamp,AM_Wrap,0,8));
        return true;
    }
    // Hands the finished composite to the post processing chain at its first override point (right after
    // TAA, before depth of field and bloom), so the capture and the viewport show it as well.
    virtual void SubscribeToPostProcessingPass(EPostProcessingPass Pass,const FSceneView& View,FPostProcessingPassDelegateArray& InOutPassCallbacks,bool bIsPassEnabled) override {
        if(Pass!=EPostProcessingPass::BeforeDOF || !PendingComposite) return;
        InOutPassCallbacks.Add(FPostProcessingPassDelegate::CreateRaw(this,&FFukaSurfaceView::AfterPass_RenderThread));
    }
    FScreenPassTexture AfterPass_RenderThread(FRDGBuilder& Graph,const FSceneView& View,const FPostProcessMaterialInputs& Inputs) {
        FScreenPassTextureSlice Slice=Inputs.GetInput(EPostProcessMaterialInput::SceneColor);
        if(!PendingComposite || !Slice.IsValid()) return FScreenPassTexture::CopyFromSlice(Graph,Slice);
        FScreenPassTexture SceneColor=FScreenPassTexture::CopyFromSlice(Graph,Slice);
        if(!PendingComposite || !SceneColor.IsValid()) return SceneColor;
        FRDGTextureRef Out=PendingComposite;
        PendingComposite=nullptr;
        UE_LOG(LogTemp,Display,TEXT("FukaReplay composite injected into post processing scene color %dx%d"),PendingRect.Width(),PendingRect.Height());
        return FScreenPassTexture(Out,SceneColor.ViewRect);
    }
    // Runs after opaque rendering and before post processing: scene colour written here reaches the
    // final image, while the same write from PostRenderBasePassDeferred is overwritten by the
    // deferred lighting pass. A match is followed by hold frames that repeat the replay and the
    // composite from the same schedule entry, so a capture a frame or two later still shows it.
    virtual void PrePostProcessPass_RenderThread(FRDGBuilder& Graph,const FSceneView& View,const FPostProcessingInputs& Inputs) override {
        const auto Frame=RenderFrame;
        static int32 DiagViews=0;
        if(bDiag && DiagViews<24) {
            ++DiagViews;
            UE_LOG(LogTemp,Display,TEXT("FukaReplay diag view %d unscaled=%s sceneCapture=%d cube=%d reflection=%d"),DiagViews,*View.UnscaledViewRect.ToString(),View.bIsSceneCapture?1:0,View.bIsSceneCaptureCube?1:0,View.bIsPlanarReflection?1:0);
        }
        if(Frame.Primitives.Num()==0 || !View.Family->Scene) return;
        // Requested times are measured on the master clock; a live window's sequence clock lands a few
        // milliseconds off, so a frame matches once it reaches the requested time minus the tolerance.
        const bool bHit=(Next<Times.Num() && Frame.Seconds>=Times[Next]-0.02);
        if(!bHit && !bHolding) return;
        if(!Inputs.SceneTextures) return;
        const FSceneTextureUniformParameters* SceneTextures=Inputs.SceneTextures->GetContents();
        if(!SceneTextures || !SceneTextures->SceneDepthTexture || !SceneTextures->SceneColorTexture) return;
        auto* Depth=SceneTextures->SceneDepthTexture;
        FRDGTextureRef Scene=SceneTextures->SceneColorTexture;
        TArray<FSkeletalMeshSceneProxy*> Proxies;
        TArray<FCachedGeometry> Geoms;
        // Actor name per replayable instance, so per actor logging can tell the plain and the _Clip
        // instance apart when a section is missing or clipped.
        TArray<FString> ReplayActors;
        // Slot material names per replayable instance, carried into the replay for the slot report.
        TArray<TArray<FString>> ReplayMaterials;
        TArray<FString> Resolved;
        for(int32 Index=0;Index<Frame.Primitives.Num();Index++) {
            const FPrimitiveComponentId& Component=Frame.Primitives[Index];
            const FString& ActorName=Frame.PrimitiveNames.IsValidIndex(Index)?Frame.PrimitiveNames[Index]:FString(TEXT("?"));
            auto* Info=View.Family->Scene->GetPrimitiveSceneInfo(Component);
            if(!Info || !Info->Proxy) {
                Resolved.Add(FString::Printf(TEXT("%s primitive %u: no PrimitiveSceneInfo for this view"),*ActorName,Component.PrimIDValue));
                continue;
            }
            auto* Proxy=static_cast<FSkeletalMeshSceneProxy*>(Info->Proxy);
            FCachedGeometry Geom;
            if(!Proxy->GetCachedGeometry(Graph,Geom) || Geom.Sections.Num()!=14 || !Geom.Sections[11].PositionBuffer || !Geom.Sections[11].IndexBuffer || !Geom.Sections[11].UVsBuffer) {
                Resolved.Add(FString::Printf(TEXT("%s primitive %u: geometry unavailable, sections=%d"),*ActorName,Component.PrimIDValue,Geom.Sections.Num()));
                if(!WarnedGeometry) {UE_LOG(LogTemp,Warning,TEXT("FukaSurface GPU cache unavailable. Sections=%d"),Geom.Sections.Num());WarnedGeometry=true;}
                continue;
            }
            Resolved.Add(FString::Printf(TEXT("%s primitive %u: replayable, sections=%d"),*ActorName,Component.PrimIDValue,Geom.Sections.Num()));
            Proxies.Add(Proxy);Geoms.Add(MoveTemp(Geom));ReplayActors.Add(ActorName);
            ReplayMaterials.Add(Frame.PrimitiveMaterials.IsValidIndex(Index)?Frame.PrimitiveMaterials[Index]:TArray<FString>());
        }
        if(bHit) {
            UE_LOG(LogTemp,Display,TEXT("FukaReplay actor scan: %d skeletal actors named Fuka1012"),Frame.Scanned);
            UE_LOG(LogTemp,Display,TEXT("FukaReplay skeletal actor inventory: %d actors own a skeletal mesh component"),Frame.SkeletalActors.Num());
            for(const FString& Line:Frame.SkeletalActors) UE_LOG(LogTemp,Display,TEXT("FukaReplay skeletal actor %s"),*Line);
            for(const FString& Line:Frame.ActorLines) UE_LOG(LogTemp,Display,TEXT("FukaReplay actor %s"),*Line);
            for(const FString& Line:Resolved) UE_LOG(LogTemp,Display,TEXT("FukaReplay view %s"),*Line);
        }
        if(Proxies.Num()==0) return;
        if(!InitTexture(Graph.RHICmdList)) return;
        const FIntRect Rect=UE::FXRenderingUtils::GetRawViewRectUnsafe(View);
        if(!bHit) ++HoldFrame;
        const bool bShoot=bHit || HoldFrame<=3;
        if(!bHit && HoldFrame<=3) UE_LOG(LogTemp,Display,TEXT("FukaReplay hold frame %d at master %.9f"),HoldFrame,Frame.Seconds);
        const FString Base=Output/(bHit?FString::Printf(TEXT("frame-%d"),Next):FString::Printf(TEXT("hold-%d"),HoldFrame));
        if(bHit) {
            HoldFrame=0;
            UE_LOG(LogTemp,Display,TEXT("FukaReplay matched time %.9f for requested %.9f (%d of %d)"),Frame.Seconds,Times[Next],Next+1,Times.Num());
            auto* Proxy=Proxies[0];
            const auto& Section=Geoms[0].Sections[11];

            auto Desc=FRDGTextureDesc::Create2D(Depth->Desc.Extent,PF_FloatRGBA,FClearValueBinding::Transparent,TexCreate_RenderTargetable|TexCreate_ShaderResource);
            FRDGTextureRef Out=Graph.CreateTexture(Desc,TEXT("OriginalFuka.Material.T22"));
            auto* P=Graph.AllocParameters<FFukaSurfacePass>();
            P->VS.Positions=Section.PositionBuffer;P->VS.Indices=Section.IndexBuffer;P->VS.UVs=Section.UVsBuffer;
            P->VS.FirstIndex=Section.IndexBaseIndex;P->VS.UVCount=Section.UVsChannelCount;
            FMatrix Local=Proxy->GetLocalToWorld();
            Local.SetOrigin(Local.GetOrigin()+View.ViewMatrices.GetPreViewTranslation());
            P->VS.LocalToTranslatedWorld=FMatrix44f(Local);
            P->VS.TranslatedWorldToClip=FMatrix44f(View.ViewMatrices.GetTranslatedWorldToClip());
            P->PS.FaceAlbedo=Albedo;P->PS.SurfaceSampler=Sampler;P->PS.MaterialMipBias=View.MaterialTextureMipBias;
            P->RenderTargets[0]=FRenderTargetBinding(Out,ERenderTargetLoadAction::EClear);
            P->RenderTargets.DepthStencil=FDepthStencilBinding(Depth,ERenderTargetLoadAction::ELoad,ERenderTargetLoadAction::ENoAction,FExclusiveDepthStencil::DepthRead_StencilNop);
            auto* Map=GetGlobalShaderMap(View.GetFeatureLevel());
            TShaderMapRef<FFukaSurfaceVS> VS(Map);TShaderMapRef<FFukaSurfacePS> PS(Map);
            Graph.AddPass(RDG_EVENT_NAME("OriginalFuka.G954.T22"),P,ERDGPassFlags::Raster,[P,VS,PS,Rect,Tris=Section.NumPrimitives](FRHICommandList& Cmd){
                FGraphicsPipelineStateInitializer State;
                Cmd.ApplyCachedRenderTargets(State);State.PrimitiveType=PT_TriangleList;
                State.BlendState=TStaticBlendState<>::GetRHI();
                State.RasterizerState=TStaticRasterizerState<FM_Solid,CM_CW>::GetRHI();
                State.DepthStencilState=TStaticDepthStencilState<false,CF_GreaterEqual>::GetRHI();
                State.BoundShaderState.VertexDeclarationRHI=GEmptyVertexDeclaration.VertexDeclarationRHI;
                State.BoundShaderState.VertexShaderRHI=VS.GetVertexShader();State.BoundShaderState.PixelShaderRHI=PS.GetPixelShader();
                SetGraphicsPipelineState(Cmd,State,0);
                Cmd.SetViewport(Rect.Min.X,Rect.Min.Y,0,Rect.Max.X,Rect.Max.Y,1);
                SetShaderParameters(Cmd,VS,VS.GetVertexShader(),P->VS);SetShaderParameters(Cmd,PS,PS.GetPixelShader(),P->PS);
                Cmd.DrawPrimitive(0,Tris,1);
            });
            FString Sections;
            for(const auto& S:Geoms[0].Sections)
                Sections+=FString::Printf(TEXT("%u %u %u %u %u %u %d %d %d %d\n"),S.SectionIndex,S.IndexBaseIndex,S.NumPrimitives,S.VertexBaseIndex,S.NumVertices,S.UVsChannelCount,!!S.PositionBuffer,!!S.TangentBuffer,!!S.IndexBuffer,!!S.UVsBuffer);
            if(auto* Forward=NativeSurface.Add(Graph,View,Proxy,Geoms[0],Depth,Rect,Albedo,Sampler)){
                AddReadbackTexturePass(Graph,RDG_EVENT_NAME("OriginalFuka.ReadNativeG954T22"),Forward,[Forward,Rect,Base](FRHICommandListImmediate& Cmd){
                    TArray<FFloat16Color> Values;Cmd.ReadSurfaceFloatData(Forward->GetRHI(),Rect,Values,(ECubeFace)0,0,0);
                    FFileHelper::SaveArrayToFile(TArrayView<const uint8>((const uint8*)Values.GetData(),Values.Num()*sizeof(FFloat16Color)),*(Base+TEXT(".native-t22.rgba16f")));
                    int32 Coverage=0;for(const auto& V:Values) Coverage+=(V.A.GetFloat()==1);
                    UE_LOG(LogTemp,Display,TEXT("FukaSurface native G954 VS, material t22 subset, %d pixels"),Coverage);
                });
            }
            if(auto* Native=NativeDepth.Add(Graph,View,Proxy->GetLocalToWorld(),Geoms[0],Rect,Depth)) {
                auto PairDesc=FRDGTextureDesc::Create2D(Depth->Desc.Extent,PF_A32B32G32R32F,FClearValueBinding::Transparent,TexCreate_RenderTargetable|TexCreate_ShaderResource);
                auto* Pair=Graph.CreateTexture(PairDesc,TEXT("OriginalFuka.DepthReadback"));
                auto* DepthArgs=Graph.AllocParameters<FFukaDepthReadPS::FParameters>();
                DepthArgs->FaceDepth=Native;DepthArgs->LiveSceneDepth=Depth;
                DepthArgs->RenderTargets[0]=FRenderTargetBinding(Pair,ERenderTargetLoadAction::EClear);
                TShaderMapRef<FFukaDepthReadPS> ReadDepth(Map);
                FPixelShaderUtils::AddFullscreenPass(Graph,Map,RDG_EVENT_NAME("OriginalFuka.CompareDepth"),ReadDepth,DepthArgs,Rect);
                AddReadbackTexturePass(Graph,RDG_EVENT_NAME("OriginalFuka.ReadNativeDepth"),Pair,[Pair,Rect,Base](FRHICommandListImmediate& Cmd){
                    TArray<FLinearColor> Pixels;
                    Cmd.ReadSurfaceData(Pair->GetRHI(),Rect,Pixels,FReadSurfaceDataFlags(RCM_MinMax));
                    FFileHelper::SaveArrayToFile(TArrayView<const uint8>((const uint8*)Pixels.GetData(),Pixels.Num()*sizeof(FLinearColor)),*(Base+TEXT(".depth4f")));
                    int32 Written=0,Exact=0;for(const auto& C:Pixels){Written+=(C.A==1);Exact+=(C.B==1);}
                    UE_LOG(LogTemp,Display,TEXT("FukaSurface native G379-family 3 draws, %d covered pixels, %d equal to actual scene depth"),Written,Exact);
                });
            }
            const FString Report=FString::Printf(TEXT("sequence=%.9f rect=%d,%d,%d,%d viewport_bias=%.9g\n%s\nsection firstIndex triangles firstVertex vertices uvCount position tangent index uv\n%s"),Frame.Seconds,Rect.Min.X,Rect.Min.Y,Rect.Max.X,Rect.Max.Y,View.MaterialTextureMipBias,*Frame.Lights,*Sections);
            FFileHelper::SaveStringToFile(Report,*(Base+TEXT(".txt")));
            const bool Done=(Next+1==Times.Num() && ExitAtEnd && HoldLimit==0);
            AddReadbackTexturePass(Graph,RDG_EVENT_NAME("OriginalFuka.ReadT22"),Out,[Out,Rect,Base,Done](FRHICommandListImmediate& Cmd){
                TArray<FFloat16Color> Values;Cmd.ReadSurfaceFloatData(Out->GetRHI(),Rect,Values,(ECubeFace)0,0,0);
                FFileHelper::SaveArrayToFile(TArrayView<const uint8>((const uint8*)Values.GetData(),Values.Num()*sizeof(FFloat16Color)),*(Base+TEXT(".rgba16f")));
                int32 Covered=0;for(auto& C:Values) if(C.A.GetFloat()==1.0f) ++Covered;
                UE_LOG(LogTemp,Display,TEXT("FukaSurface wrote %s, %d/%d pre-tonemap scene pixels"),*Base,Covered,Values.Num());
                if(Done) AsyncTask(ENamedThreads::GameThread,[](){FPlatformMisc::RequestExit(false);});
            });
        }
        Replay.SetActorNames(ReplayActors);
        Replay.SetInstanceMaterials(ReplayMaterials);
        if(bReplayLayer && !FParse::Param(FCommandLine::Get(),TEXT("FukaSurfaceNoReplay")) && Replay.Initialize(Graph.RHICmdList)) {
            if(FRDGTextureRef Accum=Replay.AddAccumulation(Graph,View,Proxies,Geoms,Depth,Rect,bDiag)) {
                const bool bCoverage=bHit && (Next==0 || bDiag || FParse::Param(FCommandLine::Get(),TEXT("FukaSurfaceCoverage")));
                if(bCoverage) {
                    Replay.SetSlotActorsPath(SlotActorsPath);
                    Replay.SetSlotActorsContext(Frame.Scanned,Frame.SkeletalActors,Frame.Seconds,Rect);
                    Replay.AddCoverage(Graph,View,Proxies,Geoms,Depth,Rect,Base,bDiag,bDepthCompare);
                }
                FRDGTextureRef Composite=Replay.Composite(Graph,View,Scene,Accum,Rect);
                PendingComposite=Composite;
                PendingRect=Rect;
                if(bShoot) {
                    AddReadbackTexturePass(Graph,RDG_EVENT_NAME("OriginalFuka.ReadAccumulation"),Accum,[Accum,Rect,Base](FRHICommandListImmediate& Cmd){
                        TArray<FFloat16Color> Values;Cmd.ReadSurfaceFloatData(Accum->GetRHI(),Rect,Values,(ECubeFace)0,0,0);
                        FFileHelper::SaveArrayToFile(TArrayView<const uint8>((const uint8*)Values.GetData(),Values.Num()*sizeof(FFloat16Color)),*(Base+TEXT(".accum.rgba16f")));
                        int32 Covered=0;double Alpha=0;
                        for(const FFloat16Color& Value:Values) if(Value.A.GetFloat()>0.001f) {++Covered;Alpha+=Value.A.GetFloat();}
                        UE_LOG(LogTemp,Display,TEXT("FukaReplay accumulation: %d covered pixels, mean alpha %.6f"),Covered,Covered?Alpha/Covered:0.0);
                    });
                    if(Composite) AddReadbackTexturePass(Graph,RDG_EVENT_NAME("OriginalFuka.ReadCompositeLayer"),Composite,[Composite,Rect,Base](FRHICommandListImmediate& Cmd){
                        TArray<FFloat16Color> Values;Cmd.ReadSurfaceFloatData(Composite->GetRHI(),Rect,Values,(ECubeFace)0,0,0);
                        FFileHelper::SaveArrayToFile(TArrayView<const uint8>((const uint8*)Values.GetData(),Values.Num()*sizeof(FFloat16Color)),*(Base+TEXT(".composite.rgba16f")));
                        // Composite writes the scene alpha back out, so coverage has to be counted on rgb.
                        int32 Covered=0,White=0;double Sum=0,MaxChannel=0;
                        for(const FFloat16Color& Value:Values) {
                            const double R=Value.R.GetFloat(),G=Value.G.GetFloat(),B=Value.B.GetFloat();
                            if(R<=0.001&&G<=0.001&&B<=0.001) continue;
                            ++Covered;Sum+=R+G+B;
                            White+=(R>1.0&&G>1.0&&B>1.0);
                            MaxChannel=FMath::Max(MaxChannel,FMath::Max(R,FMath::Max(G,B)));
                        }
                        UE_LOG(LogTemp,Display,TEXT("FukaReplay composite layer: %d non-black pixels, %d brighter than white, mean rgb %.4f max channel %.4f"),Covered,White,Covered?Sum/(3.0*Covered):0.0,MaxChannel);
                    });
                    if(!FParse::Param(FCommandLine::Get(),TEXT("FukaSurfaceNoSceneRead"))) AddReadbackTexturePass(Graph,RDG_EVENT_NAME("OriginalFuka.ReadComposite"),Scene,[Scene,Rect,Base](FRHICommandListImmediate& Cmd){
                        TArray<FFloat16Color> Values;Cmd.ReadSurfaceFloatData(Scene->GetRHI(),Rect,Values,(ECubeFace)0,0,0);
                        FFileHelper::SaveArrayToFile(TArrayView<const uint8>((const uint8*)Values.GetData(),Values.Num()*sizeof(FFloat16Color)),*(Base+TEXT(".scene.rgba16f")));
                        UE_LOG(LogTemp,Display,TEXT("FukaReplay composite written to scene color, %d pixels read back"),Values.Num());
                    });
                    const TCHAR* SceneName=Scene?Scene->Name:TEXT("null");
                    const TCHAR* FinalName=Inputs.ViewFamilyTexture?Inputs.ViewFamilyTexture->Name:TEXT("null");
                    UE_LOG(LogTemp,Display,TEXT("FukaReplay diag textures: scene=%s final=%s"),SceneName,FinalName);
                }
            }
        }
        // The presented texture is dumped for both capture modes: with the replay layer disabled this
        // is the only image of the frame (the base pass output plus post processing).
        if(bShoot) Replay.SaveFinal(Graph,Inputs.ViewFamilyTexture,Rect,Base+TEXT(".final.bgra8"));
        if(bHit) {
            ++Next;
            if(HoldLimit==0) {bHolding=false;HoldLeft=0;}
            else {bHolding=true;HoldLeft=HoldLimit>0?HoldLimit:-1;}
        } else if(HoldLeft>0 && --HoldLeft<=0) {
            bHolding=false;
            // Hold frames exist to keep the composite alive across a later capture frame; once the
            // requested schedule is exhausted the process ends with the last hold frame.
            if(ExitAtEnd && Next>=Times.Num()) AsyncTask(ENamedThreads::GameThread,[](){FPlatformMisc::RequestExit(false);});
        }
    }
};
class FOriginalFukaSurface : public IModuleInterface {
    TSharedPtr<FFukaSurfaceView,ESPMode::ThreadSafe> View;
    FDelegateHandle Handle;
    FTSTicker::FDelegateHandle MuteHandle;
    void Initialize() {
        FString Times;
        if(FParse::Param(FCommandLine::Get(),TEXT("NullRHI"))) return;
        // Without an explicit capture schedule the extension stays out of the render path entirely.
        if(!FParse::Value(FCommandLine::Get(),TEXT("FukaSurfaceTimes="),Times,false)) return;
        View=FSceneViewExtensions::NewExtension<FFukaSurfaceView>();
        // The mute cannot be applied from the view extension: hiding a section dirties the component's
        // render state, which must not happen while the view family of that frame is being built.
        if(View->HasMuteSlots()) {
            TWeakPtr<FFukaSurfaceView,ESPMode::ThreadSafe> Weak=View;
            MuteHandle=FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Weak](float){
                if(TSharedPtr<FFukaSurfaceView,ESPMode::ThreadSafe> Pinned=Weak.Pin()) Pinned->TickMute();
                return true;
            }),0.25f);
        }
    }
public:
    virtual void StartupModule() override {
        const FString Dir=IPluginManager::Get().FindPlugin(TEXT("OriginalFukaSurface"))->GetBaseDir();
        AddShaderSourceDirectoryMapping(TEXT("/FukaSurface"),Dir/TEXT("Shaders"));
        Handle=FCoreDelegates::GetOnPostEngineInit().AddRaw(this,&FOriginalFukaSurface::Initialize);
    }
    virtual void ShutdownModule() override {
        FCoreDelegates::GetOnPostEngineInit().Remove(Handle);
        if(MuteHandle.IsValid()) FTSTicker::GetCoreTicker().RemoveTicker(MuteHandle);
        View.Reset();
    }
};
IMPLEMENT_MODULE(FOriginalFukaSurface,OriginalFukaSurface)
