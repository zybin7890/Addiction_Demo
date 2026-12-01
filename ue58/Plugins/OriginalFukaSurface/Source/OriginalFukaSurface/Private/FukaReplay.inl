// Original-addiction character replay: draws all 14 skeletal sections with the original
// packaged DXBC pixel shaders, original material uniforms and the original texture mips.
#pragma once
#include "GlobalRenderResources.h"
#include "CommonRenderResources.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "SkeletalRenderPublic.h"
#include "RHIResourceUtils.h"
#include "FukaReplayTable.inl"

BEGIN_SHADER_PARAMETER_STRUCT(FFukaReplayPassParameters,)
    RENDER_TARGET_BINDING_SLOTS()
END_SHADER_PARAMETER_STRUCT()

// Premultiplied "over" composite of the accumulated character layers onto the scene color.
// The accumulation buffer holds src_color*src_alpha over the sections drawn before, so writing
// accum.rgb + scene.rgb*(1-accum.a) reproduces the operator the original scene-color pass used.
class FFukaCompositeVS : public FGlobalShader {
    DECLARE_GLOBAL_SHADER(FFukaCompositeVS);
    SHADER_USE_PARAMETER_STRUCT(FFukaCompositeVS,FGlobalShader);
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters,)
    END_SHADER_PARAMETER_STRUCT()
};
class FFukaCompositePS : public FGlobalShader {
    DECLARE_GLOBAL_SHADER(FFukaCompositePS);
    SHADER_USE_PARAMETER_STRUCT(FFukaCompositePS,FGlobalShader);
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters,)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D,SceneCopy)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D,Accum)
        RENDER_TARGET_BINDING_SLOTS()
    END_SHADER_PARAMETER_STRUCT()
};
IMPLEMENT_GLOBAL_SHADER(FFukaCompositeVS,"/FukaSurface/FukaSurface.usf","CompositeVS",SF_Vertex);
IMPLEMENT_GLOBAL_SHADER(FFukaCompositePS,"/FukaSurface/FukaSurface.usf","CompositePS",SF_Pixel);

class FFukaReplay {
    struct FDraw {
        FVertexShaderRHIRef VS;
        FPixelShaderRHIRef PS;
        FUniformBufferRHIRef ViewUB,PrimUB,VFUB,ZeroUB,MatUB;
        int32 MatCBReg=3;
        int32 NumSamp=0;
        FShaderResourceViewRHIRef UV,Basis,Colors;
        FBufferRHIRef Positions,IB;
        uint32 NumVertices=0,First=0,Tris=0;
        TArray<TPair<int32,FTextureRHIRef>> Textures;
        TArray<TPair<int32,FRHIShaderResourceView*>> Buffers;
        TArray<FString> TexDesc;
        int32 Slot=0;
    };
    struct FSlot {
        FVertexShaderRHIRef VS;
        FPixelShaderRHIRef PS;
        FUniformBufferLayoutRHIRef MatLayout;
        TArray<uint8> MatBytes;
        int32 MatCBReg=3;
        int32 NumCB=4,NumSRV=0,NumSamp=0;
        const FFukaTexBind* Mats=nullptr;int32 NumMats=0;
        const FFukaTexBind* Defs=nullptr;int32 NumDefs=0;
    };
    FVertexDeclarationRHIRef Declaration;
    FUniformBufferLayoutRHIRef ViewLayout,PrimitiveLayout,VFLayout,ZeroLayout;
    FUniformBufferRHIRef ForwardUB;
    TMap<int32,FUniformBufferLayoutRHIRef> MatLayouts;
    TMap<FString,FTextureRHIRef> TexCache;
    FTextureRHIRef White,Black,FlatNormal,VolF,Arr2D,CubeArr,Ramp;
    FSamplerStateRHIRef Sampler;
    FRHIShaderResourceView* NullBuffer=nullptr;
    // Original G954 bindings captured from the live game (SDR70-G954 fixture). The forward lighting
    // constant block and the light record buffers are frame state that the material does not carry,
    // so they are loaded verbatim instead of being reconstructed. Index order: t3,t4,t5,t6,t16.
    FShaderResourceViewRHIRef CaptureViews[5];
    FBufferRHIRef CaptureBuffers[5];
    bool bForwardCaptured=false;
    // Captured G954 draw textures (fixture SDR70-G954, repacked into Resources/OriginalCapture/*.fct).
    // They are addressed by the original t register and only replace the packaged texture on the
    // sections named on the command line, so the effect stays attributable to one section at a time.
    TMap<int32,FTextureRHIRef> CaptureTex;
    TSet<int32> CaptureSlots;
    bool bCaptureAny=false;
    int32 CaptureLoaded=0;
    // PS CB1 (primitive constants) captured verbatim from the original draw: it carries the state the
    // material does not reproduce, above all Primitive.LightingChannelMask = 4.
    bool bPrimCaptured=false;
    TArray<uint8> PrimBytes;
    // Byte offset of the forward lighting block (PS CB2) inside the captured root CBVs.
    int32 ForwardOffset=2818048;
    // Per instance actor name, so the plain and the _Clip instance can be told apart in the log.
    TArray<FString> ActorNames;
    // Sections muted on the stock component (-OriginalMuteSlots) have to be skipped here as well, or the
    // replay would paint the section back on top of the geometry the mute was meant to expose.
    TArray<bool> Muted;
    // Per instance per slot material name, read on the game thread where the component is reachable.
    TArray<TArray<FString>> InstanceMaterials;
    // -FukaSurfaceSlotActors=<file>: per instance/slot report (actor, section, material, coverage).
    FString SlotActorsPath;
    TArray<FString> SkeletalInventory;
    int32 ScannedActors=0;
    double ReportTime=-1.0;
    FIntPoint ReportExtent=FIntPoint(0,0);
    bool bReady=false;
    FString Dir;
    TArray<FSlot> Slots;

    // Wraps raw packaged DXBC into an FShaderCode with the resource counts the RHI expects.
    static bool BuildCode(const FString& Path,int32 NumCB,int32 NumSRV,int32 NumSampler,FShaderCode& Code,TArray<uint8>& Raw) {
        if(!FFileHelper::LoadFileToArray(Raw,*Path)) return false;
        FShaderResourceTable Table{};
        {FMemoryWriter Writer(Code.GetWriteAccess());Writer<<Table;}
        Code.GetWriteAccess().Append(Raw);
        FShaderCodePackedResourceCounts Counts{};
        Counts.NumCBs=NumCB;Counts.NumSRVs=NumSRV;Counts.NumSamplers=NumSampler;
        Code.AddOptionalData(Counts);
        return true;
    }

    FTextureRHIRef LoadDDS(FRHICommandListImmediate& Cmd,const FString& File) {
        if(const auto* Cached=TexCache.Find(File)) return *Cached;
        FTextureRHIRef Result=White;
        TArray<uint8> Raw;
        if(FFileHelper::LoadFileToArray(Raw,*(Dir/TEXT("OriginalTextures")/(File+TEXT(".dds"))))) {
            const uint8* Bytes=Raw.GetData();
            auto U32=[&](int32 Offset) { uint32 Value; FMemory::Memcpy(&Value,Bytes+Offset,4); return Value; };
            if(Raw.Num()>148 && FCStringAnsi::Strncmp((const char*)Bytes,"DDS ",4)==0 && FCStringAnsi::Strncmp((const char*)Bytes+84,"DX10",4)==0) {
                const uint32 Width=U32(16),Height=U32(12),Mips=U32(28),Dxgi=U32(128);
                // DXGI value -> (engine format, sRGB, block layout). Every original DDS carries a DX10
                // header, so the format is derived from the DXGI value through one table: DXGI 72
                // (BC1_UNORM_SRGB) was missing from the hand written chain and fell back to white.
                struct FDXGIFormat { uint32 Dxgi; EPixelFormat Format; bool bSrgb; bool bBlockCompressed; uint32 BlockBytes; };
                static const FDXGIFormat Formats[]={
                    {10,PF_FloatRGBA,false,false,8},
                    {28,PF_R8G8B8A8,false,false,4},{29,PF_R8G8B8A8,true,false,4},
                    {71,PF_DXT1,false,true,8},{72,PF_DXT1,true,true,8},
                    {77,PF_DXT5,false,true,16},{78,PF_DXT5,true,true,16},
                    {80,PF_BC4,false,true,8},{81,PF_BC4,true,true,8},
                    {83,PF_BC5,false,true,16},{84,PF_BC5,true,true,16},
                    {87,PF_B8G8R8A8,false,false,4},{88,PF_B8G8R8A8,true,false,4},
                    {95,PF_BC6H,false,true,16},{96,PF_BC6H,true,true,16},
                    {98,PF_BC7,false,true,16},{99,PF_BC7,true,true,16},
                };
                bool bSrgb=false,bBC=false;
                EPixelFormat Format=PF_Unknown;
                uint32 BlockBytes=4;
                for(const FDXGIFormat& Entry:Formats) {
                    if(Entry.Dxgi!=Dxgi) continue;
                    Format=Entry.Format;bSrgb=Entry.bSrgb;bBC=Entry.bBlockCompressed;BlockBytes=Entry.BlockBytes;
                    break;
                }
                if(Format==PF_Unknown) UE_LOG(LogTemp,Error,TEXT("FukaReplay unsupported DDS DXGI format %u in %s"),Dxgi,*File);
                if(Format!=PF_Unknown && Width>0 && Height>0 && Mips>0 && Mips<=16) {
                    auto Desc=FRHITextureCreateDesc::Create2D(TEXT("OriginalFuka.ReplayTexture"),Width,Height,Format).SetNumMips(Mips)
                        .SetFlags(TexCreate_ShaderResource|(bSrgb?TexCreate_SRGB:TexCreate_None)).SetInitialState(ERHIAccess::SRVMask);
                    auto Texture=Cmd.CreateTexture(Desc);
                    bool bOk=Texture.IsValid();
                    int64 Offset=148;
                    for(uint32 Mip=0;bOk && Mip<Mips;Mip++) {
                        const uint32 MipWidth=FMath::Max(1u,Width>>Mip),MipHeight=FMath::Max(1u,Height>>Mip);
                        const uint32 Rows=bBC?FMath::DivideAndRoundUp(MipHeight,4u):MipHeight;
                        const uint32 SrcPitch=(bBC?FMath::DivideAndRoundUp(MipWidth,4u):MipWidth)*BlockBytes;
                        if(Offset+(int64)Rows*SrcPitch>Raw.Num()) { bOk=false;break; }
                        uint32 DstPitch=0;
                        uint8* Dst=(uint8*)Cmd.LockTexture2D(Texture,Mip,RLM_WriteOnly,DstPitch,false);
                        if(!Dst) { bOk=false;break; }
                        for(uint32 Row=0;Row<Rows;Row++) FMemory::Memcpy(Dst+Row*DstPitch,Bytes+Offset+Row*SrcPitch,SrcPitch);
                        Cmd.UnlockTexture2D(Texture,Mip,false);
                        Offset+=((int64)Rows)*SrcPitch;
                    }
                    if(bOk) Result=Texture;
                    else UE_LOG(LogTemp,Error,TEXT("FukaReplay failed reading mip chain of %s"),*File);
                }
            }
        }
        if(Result==White && File!=TEXT("WhiteSquareTexture")) UE_LOG(LogTemp,Warning,TEXT("FukaReplay texture fell back to white: %s"),*File);
        TexCache.Add(File,Result);
        return Result;
    }

    FTextureRHIRef MakeFlatNormal(FRHICommandListImmediate& Cmd) {
        auto Desc=FRHITextureCreateDesc::Create2D(TEXT("OriginalFuka.FlatNormal"),4,4,PF_R8G8B8A8).SetFlags(TexCreate_ShaderResource).SetInitialState(ERHIAccess::SRVMask);
        auto Texture=Cmd.CreateTexture(Desc);
        if(!Texture.IsValid()) return Black;
        uint32 Pitch=0;
        uint8* Dst=(uint8*)Cmd.LockTexture2D(Texture,0,RLM_WriteOnly,Pitch,false);
        if(!Dst) return Black;
        for(int32 Row=0;Row<4;Row++) for(int32 Col=0;Col<4;Col++) {
            uint8* Pixel=Dst+Row*Pitch+Col*4;
            Pixel[0]=128;Pixel[1]=128;Pixel[2]=255;Pixel[3]=255;
        }
        Cmd.UnlockTexture2D(Texture,0,false);
        return Texture;
    }

    // Dummy textures for the engine environment slots (reflection cube array / shadow array / volumes).
    // Only the first plane is initialised; those slots are not reconstructible (see degradations.md).
    FTextureRHIRef MakeDummy(FRHICommandListImmediate& Cmd,const TCHAR* Name,bool bCube) {
        FTextureRHIRef Texture;
        if(bCube) Texture=Cmd.CreateTexture(FRHITextureCreateDesc::CreateCubeArray(Name,4,1,PF_FloatRGBA).SetFlags(TexCreate_ShaderResource).SetInitialState(ERHIAccess::SRVMask));
        else Texture=Cmd.CreateTexture(FRHITextureCreateDesc::Create2DArray(Name,4,4,1,PF_FloatRGBA).SetFlags(TexCreate_ShaderResource).SetInitialState(ERHIAccess::SRVMask));
        if(!Texture.IsValid()) return Black;
        uint32 Pitch=0;
        uint8* Dst=(uint8*)Cmd.LockTexture2D(Texture,0,RLM_WriteOnly,Pitch,false);
        if(Dst) {
            FMemory::Memzero(Dst,(SIZE_T)Pitch*4);
            Cmd.UnlockTexture2D(Texture,0,false);
        }
        return Texture;
    }

    FUniformBufferLayoutRHIRef GetMatLayout(int32 Bytes) {
        if(const auto* Found=MatLayouts.Find(Bytes)) return *Found;
        auto Layout=RHICreateUniformBufferLayout(FRHIUniformBufferLayoutInitializer(*FString::Printf(TEXT("OriginalFuka.Replay.Mat%d"),Bytes),Bytes));
        MatLayouts.Add(Bytes,Layout);
        return Layout;
    }

    // Register -> texture. A captured texture replaces the packaged/dummy one for the same t
    // register when the section replays captured resources (buffer registers go through ResolveBuffer).
    FTextureRHIRef Resolve(const FFukaTexBind& Bind,FRHICommandListImmediate& Cmd,bool bCapture) {
        if(bCapture) { if(const FTextureRHIRef* Captured=CaptureTex.Find(Bind.T)) return *Captured; }
        switch(Bind.Kind) {
        case EFukaTexKind::Dds: return LoadDDS(Cmd,Bind.File);
        case EFukaTexKind::Black: return Black;
        case EFukaTexKind::FlatNormal: return FlatNormal;
        case EFukaTexKind::Ramp: return Ramp;
        case EFukaTexKind::Arr2D: return Arr2D;
        case EFukaTexKind::CubeArr: return CubeArr;
        case EFukaTexKind::VolU:
        case EFukaTexKind::VolF: return VolF;
        default: return White;
        }
    }

    // Light / shadow / cluster record buffers bound by the original forward pass. Registers that the
    // capture table does not cover keep the engine null buffer (documented degradation D7).
    FRHIShaderResourceView* ResolveBuffer(int32 Register) {
        const int32 Index=Register==3?0:Register==4?1:Register==5?2:Register==6?3:Register==16?4:-1;
        if(Index>=0 && CaptureViews[Index].IsValid()) return CaptureViews[Index].GetReference();
        return NullBuffer;
    }


    struct FCaptureTex { int32 Register; const TCHAR* File; EPixelFormat Format; int32 Mode; };

    // Register -> captured texture. Mode: 0 = 2D, 1 = 3D volume, 2 = 2D array. The engine format comes
    // from the original SRV description (resolved.json), not from the container's DXGI/format byte.
    static const FCaptureTex* CaptureTable(int32& Count) {
        static const FCaptureTex Table[]={
            {0, TEXT("srv-t00.fct"),PF_R8G8B8A8_UINT,1},
            {1, TEXT("srv-t01.fct"),PF_R8,1},
            {2, TEXT("srv-t02.fct"),PF_FloatRGBA,0},
            {8, TEXT("srv-t08.fct"),PF_B8G8R8A8,0},
            {9, TEXT("srv-t09.fct"),PF_R16F,0},
            {10,TEXT("srv-t10.fct"),PF_B8G8R8A8,0},
            {11,TEXT("srv-t11.fct"),PF_B8G8R8A8,0},
            {12,TEXT("srv-t12.fct"),PF_B8G8R8A8,0},
            {13,TEXT("srv-t13.fct"),PF_B8G8R8A8,0},
            {14,TEXT("srv-t14.fct"),PF_B8G8R8A8,0},
            {17,TEXT("srv-t17.fct"),PF_FloatRGBA,0},
            {18,TEXT("srv-t18.fct"),PF_R8G8B8A8,2},
            {19,TEXT("srv-t19.fct"),PF_FloatRGBA,0},
        };
        Count=UE_ARRAY_COUNT(Table);
        return Table;
    }

    // Loads one captured texture. Container layout: nine uint32 (magic 'FCT1', dim, width, height,
    // depthOrSlices, mips, format, srvFormat, viewDimension), the subresource count, then per
    // subresource {mip, slice, rowBytes, rows, payloadOffset, bytes} and the payload. Offsets are
    // relative to the start of the payload. Volumes have no lock API, so one mip's slices are packed
    // into a tight buffer and handed to the RHI, which copies into its own 256 byte aligned allocation.
    bool LoadCaptureTexture(FRHICommandListImmediate& Cmd,const FCaptureTex& Entry) {
        TArray<uint8> Raw;
        if(!FFileHelper::LoadFileToArray(Raw,*(Dir/TEXT("OriginalCapture")/Entry.File)) || Raw.Num()<40) {
            UE_LOG(LogTemp,Warning,TEXT("FukaReplay capture texture %s missing"),Entry.File);
            return false;
        }
        const uint8* Bytes=Raw.GetData();
        auto U32=[&](int32 Offset) { uint32 Value=0; FMemory::Memcpy(&Value,Bytes+Offset,4); return Value; };
        const uint32 Magic=U32(0),Width=U32(8),Height=U32(12),DepthOrSlices=U32(16),Mips=U32(20),Count=U32(36);
        if(Magic!=0x31544346u || Count==0 || Mips==0 || Width==0 || Height==0 || DepthOrSlices==0) {
            UE_LOG(LogTemp,Warning,TEXT("FukaReplay capture texture %s has an unexpected header"),Entry.File);
            return false;
        }
        FRHITextureCreateDesc Desc=Entry.Mode==1
            ?FRHITextureCreateDesc::Create3D(Entry.File,Width,Height,DepthOrSlices,Entry.Format)
            :(Entry.Mode==2
                ?FRHITextureCreateDesc::Create2DArray(Entry.File,Width,Height,DepthOrSlices,Entry.Format)
                :FRHITextureCreateDesc::Create2D(Entry.File,Width,Height,Entry.Format));
        Desc.SetNumMips(Mips).SetFlags(TexCreate_ShaderResource).SetInitialState(ERHIAccess::SRVMask);
        FTextureRHIRef Texture=Cmd.CreateTexture(Desc);
        if(!Texture.IsValid()) {
            UE_LOG(LogTemp,Warning,TEXT("FukaReplay capture texture %s could not be created"),Entry.File);
            return false;
        }
        const int64 Payload=40+int64(Count)*24;
        bool bOk=true;
        int32 Uploaded=0;
        if(Entry.Mode==1) {
            for(uint32 Mip=0;bOk && Mip<Mips;Mip++) {
                const uint32 Depth=FMath::Max(1u,DepthOrSlices>>Mip);
                uint32 RowBytes=0;
                TArray<uint8> Tight;
                for(uint32 Slice=0;bOk && Slice<Depth;Slice++) {
                    int32 Found=-1;
                    for(uint32 S=0;S<Count;S++) {
                        const int32 Rec=40+int32(S)*24;
                        if(U32(Rec)==Mip && U32(Rec+4)==Slice) { Found=Rec; break; }
                    }
                    if(Found<0) { bOk=false; break; }
                    const uint32 Row=U32(Found+8),Rows=U32(Found+12),Offset=U32(Found+16),Size=U32(Found+20);
                    const int64 Src=Payload+Offset;
                    if(Row*Rows!=Size || Rows==0 || Src+Size>Raw.Num()) { bOk=false; break; }
                    if(Slice==0) RowBytes=Row;
                    const int32 Dest=Tight.Num();
                    Tight.AddUninitialized((int32)Size);
                    FMemory::Memcpy(Tight.GetData()+Dest,Bytes+Src,Size);
                }
                if(!bOk) break;
                Cmd.UpdateTexture3D(Texture,Mip,FUpdateTextureRegion3D(0,0,0,0,0,0,Width,Height,Depth),RowBytes,RowBytes*Height,Tight.GetData());
                ++Uploaded;
            }
        } else {
            for(uint32 S=0;bOk && S<Count;S++) {
                const int32 Rec=40+int32(S)*24;
                const uint32 Mip=U32(Rec),Slice=U32(Rec+4),RowBytes=U32(Rec+8),Rows=U32(Rec+12),Offset=U32(Rec+16),Size=U32(Rec+20);
                const int64 Src=Payload+Offset;
                if(Mip>=Mips || RowBytes==0 || Rows==0 || int64(RowBytes)*Rows!=Size || Src+Size>Raw.Num()) { bOk=false; break; }
                uint32 DstPitch=0;
                uint8* Dst=(uint8*)(Entry.Mode==2
                    ?Cmd.LockTexture2DArray(Texture,Slice,Mip,RLM_WriteOnly,DstPitch,false)
                    :Cmd.LockTexture2D(Texture,Mip,RLM_WriteOnly,DstPitch,false));
                if(!Dst) { bOk=false; break; }
                for(uint32 Row=0;Row<Rows;Row++) FMemory::Memcpy(Dst+Row*DstPitch,Bytes+Src+Row*RowBytes,RowBytes);
                if(Entry.Mode==2) Cmd.UnlockTexture2DArray(Texture,Slice,Mip,false); else Cmd.UnlockTexture2D(Texture,Mip,false);
                ++Uploaded;
            }
        }
        if(!bOk) {
            UE_LOG(LogTemp,Error,TEXT("FukaReplay capture texture %s could not be uploaded (%d of %u subresources)"),Entry.File,Uploaded,Count);
            return false;
        }
        CaptureTex.Add(Entry.Register,Texture);
        UE_LOG(LogTemp,Display,TEXT("FukaReplay capture t%d <- %s %ux%ux%u mips=%u subresources=%d format=%d"),Entry.Register,Entry.File,Width,Height,DepthOrSlices,Mips,Uploaded,(int32)Entry.Format);
        return true;
    }

    void LoadCaptureTextures(FRHICommandListImmediate& Cmd) {
        int32 Count=0;
        const FCaptureTex* Table=CaptureTable(Count);
        for(int32 Index=0;Index<Count;Index++) if(LoadCaptureTexture(Cmd,Table[Index])) ++CaptureLoaded;
        UE_LOG(LogTemp,Display,TEXT("FukaReplay captured draw resources: %d of %d textures loaded"),CaptureLoaded,Count);
    }

public:
    // The capture is enabled per section so its effect can be attributed to one section at a time.
    void SetCaptureSlots(const TArray<int32>& InSlots) {
        CaptureSlots.Empty();
        for(int32 Slot:InSlots) if(Slot>=0 && Slot<14) CaptureSlots.Add(Slot);
        bCaptureAny=CaptureSlots.Num()>0;
    }
    void SetForwardOffset(int32 Offset) { ForwardOffset=Offset; }
    void SetActorNames(const TArray<FString>& InNames) { ActorNames=InNames; }
    void SetMutedSlots(const TArray<bool>& InMuted) { Muted=InMuted; }
    void SetInstanceMaterials(const TArray<TArray<FString>>& InMaterials) { InstanceMaterials=InMaterials; }
    void SetSlotActorsPath(const FString& InPath) { SlotActorsPath=InPath; }
    void SetSlotActorsContext(int32 InScanned,const TArray<FString>& InInventory,double InSeconds,const FIntRect& Rect) {
        ScannedActors=InScanned;SkeletalInventory=InInventory;ReportTime=InSeconds;ReportExtent=FIntPoint(Rect.Width(),Rect.Height());
    }

    bool Initialize(FRHICommandListImmediate& Cmd) {
        if(bReady) return true;
        TSharedPtr<IPlugin> Plugin=IPluginManager::Get().FindPlugin(TEXT("OriginalFukaSurface"));
        if(!Plugin) return false;
        Dir=Plugin->GetBaseDir()/TEXT("Resources");
        UE_LOG(LogTemp,Display,TEXT("FukaReplay rasterizer cull %d (0=CW 1=CCW 2=None), sanitize=%d"),CullMode(),SanitizeEnabled()?1:0);
        White=GWhiteTexture->TextureRHI;
        Black=GBlackTexture->TextureRHI;
        VolF=GBlackVolumeTexture->TextureRHI;
        NullBuffer=GNullVertexBuffer.VertexBufferSRV;
        FlatNormal=MakeFlatNormal(Cmd);
        Arr2D=MakeDummy(Cmd,TEXT("OriginalFuka.ReplayArr2D"),false);
        CubeArr=MakeDummy(Cmd,TEXT("OriginalFuka.ReplayCubeArr"),true);
        Ramp=LoadDDS(Cmd,TEXT("DefaultToneStandardAttenRamp"));
        if(bCaptureAny) LoadCaptureTextures(Cmd);
        {
            // The captured primitive block carries what the replay cannot reconstruct, above all
            // Primitive.LightingChannelMask (row 24 .w = 4) that selects the captured light records.
            TArray<uint8> Primitive;
            if(FFileHelper::LoadFileToArray(Primitive,*(Dir/TEXT("OriginalBindings")/TEXT("cb1-primitive.bin"))) && Primitive.Num()==400) {
                PrimBytes=MoveTemp(Primitive);
                const int32 PrimBad=SanitizeFloats(reinterpret_cast<float*>(PrimBytes.GetData()),PrimBytes.Num()/4);
                UE_LOG(LogTemp,Display,TEXT("FukaReplay primitive constants non-finite %d (sanitize=%d)"),PrimBad,SanitizeEnabled()?1:0);
                bPrimCaptured=true;
            }
        }
        Sampler=RHICreateSamplerState(FSamplerStateInitializerRHI(SF_AnisotropicLinear,AM_Clamp,AM_Clamp,AM_Wrap,0,8));
        FVertexDeclarationElementList Elements;Elements.Add(FVertexElement(0,0,VET_Float3,0,12));
        Declaration=PipelineStateCache::GetOrCreateVertexDeclaration(Elements);
        ViewLayout=RHICreateUniformBufferLayout(FRHIUniformBufferLayoutInitializer(TEXT("OriginalFuka.Replay.View"),196*16));
        PrimitiveLayout=RHICreateUniformBufferLayout(FRHIUniformBufferLayoutInitializer(TEXT("OriginalFuka.Replay.Primitive"),25*16));
        VFLayout=RHICreateUniformBufferLayout(FRHIUniformBufferLayoutInitializer(TEXT("OriginalFuka.Replay.VertexFactory"),16));
        ZeroLayout=RHICreateUniformBufferLayout(FRHIUniformBufferLayoutInitializer(TEXT("OriginalFuka.Replay.Zero"),2*16));
        {
            // Forward lighting constants (PS CB2, 2882 float4). The captured original block is used when
            // present; the synthetic fixture below only covers the rows the face shader touches and is
            // kept as a fallback so a missing capture cannot break the whole replay.
            alignas(16) FVector4f Forward[2882];FMemory::Memzero(Forward,sizeof(Forward));
            TArray<uint8> Captured;
            // The captured forward block at the fixture address is stale (forward[2].x reads 6 where 8
            // is expected), so the source address is selectable and the three root CBV offsets
            // (b0 1011712, b1 2483200, b2 2818048) are scanned from the command line.
            const FString ForwardFile=FString::Printf(TEXT("cb2-at%d.bin"),ForwardOffset);
            bool bForwardLoaded=FFileHelper::LoadFileToArray(Captured,*(Dir/TEXT("OriginalBindings")/ForwardFile)) && Captured.Num()==(int32)sizeof(Forward);
            if(!bForwardLoaded) bForwardLoaded=FFileHelper::LoadFileToArray(Captured,*(Dir/TEXT("OriginalBindings")/TEXT("cb2-forward.bin"))) && Captured.Num()==(int32)sizeof(Forward);
            if(bForwardLoaded) {
                FMemory::Memcpy(Forward,Captured.GetData(),sizeof(Forward));
                const int32 ForwardBad=SanitizeFloats(reinterpret_cast<float*>(Forward),2882*4);
                UE_LOG(LogTemp,Display,TEXT("FukaReplay forward constants non-finite %d (sanitize=%d)"),ForwardBad,SanitizeEnabled()?1:0);
                bForwardCaptured=true;
            } else {
                Forward[1]=FVector4f(1,1,1,0);
                Forward[2]=FVector4f(8,0,0,0);
                Forward[3]=FVector4f(0,1,1,0);
                Forward[2878]=FVector4f(0,1,0,0);
                Forward[2879]=FVector4f(1,0,1,1);
                Forward[2881]=FVector4f(0,0,0,0);
            }
            auto Layout=RHICreateUniformBufferLayout(FRHIUniformBufferLayoutInitializer(TEXT("OriginalFuka.Replay.Forward"),2882*16));
            ForwardUB=RHICreateUniformBuffer(Forward,Layout,UniformBuffer_MultiFrame);
            UE_LOG(LogTemp,Display,TEXT("FukaReplay forward lighting constants %s (source offset %d)"),bForwardCaptured?TEXT("loaded from capture cb2"):TEXT("from synthetic fixture"),ForwardOffset);
        }
        {
            struct FCaptureBuf { const TCHAR* File; EPixelFormat Format; uint32 Stride; int32 View; int32 Register; };
            static const FCaptureBuf Bufs[]={
                {TEXT("t3-lights.bin"),PF_A32B32G32R32F,16,0,3},
                {TEXT("t4-locallights.bin"),PF_A32B32G32R32F,16,1,4},
                {TEXT("t5.bin"),PF_R32_UINT,4,2,5},
                {TEXT("t6.bin"),PF_R16_UINT,2,3,6},
                {TEXT("t16.bin"),PF_R32_UINT,4,4,16},
            };
            for(const FCaptureBuf& Buf:Bufs) {
                TArray<uint8> Bytes;
                if(!FFileHelper::LoadFileToArray(Bytes,*(Dir/TEXT("OriginalBindings")/Buf.File))) continue;
                int32 Bad=0;
                if(Buf.Format==PF_A32B32G32R32F) {
                    Bad=SanitizeFloats(reinterpret_cast<float*>(Bytes.GetData()),Bytes.Num()/4);
                    UE_LOG(LogTemp,Display,TEXT("FukaReplay capture buffer %s non-finite %d (sanitize=%d)"),Buf.File,Bad,SanitizeEnabled()?1:0);
                }
                FBufferRHIRef Buffer=UE::RHIResourceUtils::CreateBufferFromArray(Cmd,Buf.File,EBufferUsageFlags::ShaderResource|EBufferUsageFlags::Static,Buf.Stride,Bytes.GetData(),(uint32)Bytes.Num());
                if(!Buffer.IsValid()) { UE_LOG(LogTemp,Warning,TEXT("FukaReplay capture buffer %s could not be created"),Buf.File);continue; }
                CaptureBuffers[Buf.View]=Buffer;
                CaptureViews[Buf.View]=Cmd.CreateShaderResourceView(Buffer,FRHIViewDesc::CreateBufferSRV().SetType(FRHIViewDesc::EBufferType::Typed).SetFormat(Buf.Format));
                UE_LOG(LogTemp,Display,TEXT("FukaReplay capture buffer t%d <- %s (%d bytes, %d elements)"),Buf.Register,Buf.File,Bytes.Num(),Bytes.Num()/(int32)Buf.Stride);
            }
        }
        Slots.SetNum(14);
        TMap<FString,FVertexShaderRHIRef> VertexShaders;
        int32 Loaded=0;
        for(int32 Index=0;Index<14;Index++) {
            const FFukaSlotBind& Bind=GFukaSlots[Index];
            FSlot& Slot=Slots[Index];
            // Each slot must keep the vertex shader its original PSO was compiled with: the packaged
            // DXBC input/output signatures differ (7cd46b77 writes SV_POSITION at register 5,
            // 7aac1656 at 4), and D3D12 rejects a mismatched VS/PS pair with E_INVALIDARG.
            if(FVertexShaderRHIRef* Cached=VertexShaders.Find(FString(Bind.VSSha))) {
                Slot.VS=*Cached;
            } else {
                FShaderCode VSCode;TArray<uint8> VSRaw;
                if(BuildCode(Dir/TEXT("OriginalPrograms")/(FString(Bind.VSSha)+TEXT(".dxbc")),Bind.VSNumCB,Bind.VSNumSRV,Bind.VSNumSamp,VSCode,VSRaw)) {
                    Slot.VS=RHICreateVertexShader(FRHICreateShaderDesc(VSCode.GetReadView()));
                    if(Slot.VS) Slot.VS->SetHash(FShaderHash(FXxHash64::HashBuffer(VSRaw.GetData(),VSRaw.Num())));
                }
                VertexShaders.Add(FString(Bind.VSSha),Slot.VS);
            }
            FShaderCode Code;TArray<uint8> Raw;
            if(BuildCode(Dir/TEXT("OriginalPrograms")/(FString(Bind.PSSha)+TEXT(".dxbc")),Bind.NumCB,Bind.NumSRV,Bind.NumSamp,Code,Raw)) {
                Slot.PS=RHICreatePixelShader(FRHICreateShaderDesc(Code.GetReadView()));
                if(Slot.PS) Slot.PS->SetHash(FShaderHash(FXxHash64::HashBuffer(Raw.GetData(),Raw.Num())));
            }
            TArray<uint8> Material;
            if(!Slot.PS || !Slot.VS || !FFileHelper::LoadFileToArray(Material,*(Dir/TEXT("OriginalUniforms")/Bind.CB3)) || Material.Num()<16) {
                UE_LOG(LogTemp,Error,TEXT("FukaReplay section %d unavailable (pixel shader %d, vertex shader %d, material constants %d bytes)"),Index,Slot.PS?1:0,Slot.VS?1:0,Material.Num());
                continue;
            }
            Slot.MatBytes=MoveTemp(Material);
            Slot.MatLayout=GetMatLayout(Slot.MatBytes.Num());
            Slot.MatCBReg=Bind.MatCBReg;Slot.NumCB=Bind.NumCB;Slot.NumSRV=Bind.NumSRV;Slot.NumSamp=Bind.NumSamp;
            Slot.Mats=Bind.Mats;Slot.NumMats=Bind.NumMats;Slot.Defs=Bind.Defs;Slot.NumDefs=Bind.NumDefs;
            ++Loaded;
        }
        for(int32 Index=0;Index<14;Index++) {
            for(int32 M=0;M<Slots[Index].NumMats;M++) {
                if(Slots[Index].Mats[M].Kind==EFukaTexKind::Dds) LoadDDS(Cmd,Slots[Index].Mats[M].File);
            }
        }
        bReady=(Loaded==14);
        UE_LOG(LogTemp,Display,TEXT("FukaReplay ready=%d with %d/14 original section pixel shaders"),bReady?1:0,Loaded);
        return bReady;
    }

    // One draw per section: original PS bytecode, original material constants, original texture mips,
    // view/primitive/vertex-factory constant buffers derived from the live scene view.
    void Prepare(FRHICommandListImmediate& Cmd,const FSceneView& View,FSkeletalMeshSceneProxy* Proxy,const FCachedGeometry& Geom,
        const FIntRect& Rect,const TArray<int32>& SlotIndices,TArray<FDraw>& Out) {
        const auto& RenderData=Proxy->GetMeshObject()->GetSkeletalMeshRenderData().LODRenderData[Geom.LODIndex];
        const auto& Color=RenderData.StaticVertexBuffers.ColorVertexBuffer;
        alignas(16) FVector4f ViewCB[196];FMemory::Memzero(ViewCB,sizeof(ViewCB));
        const FMatrix44f TranslatedWorldToClip(View.ViewMatrices.GetTranslatedWorldToClip());
        FMemory::Memcpy(ViewCB,&TranslatedWorldToClip,64);
        FMatrix44f ClipToTranslatedWorld(View.ViewMatrices.GetInvViewProjectionMatrix());
        const FVector PreViewTranslation=View.ViewMatrices.GetPreViewTranslation();
        ClipToTranslatedWorld.M[3][0]+=PreViewTranslation.X;
        ClipToTranslatedWorld.M[3][1]+=PreViewTranslation.Y;
        ClipToTranslatedWorld.M[3][2]+=PreViewTranslation.Z;
        FMemory::Memcpy(ViewCB+48,&ClipToTranslatedWorld,64);
        ViewCB[66]=FVector4f(0.5f,-0.5f,0.5f,0.5f);
        ViewCB[70]=FVector4f(FVector3f(PreViewTranslation),0);
        // Screen-space convention of the captured original: [129]=viewport min, [130]=viewport size and
        // reciprocals, [131]=full buffer size and reciprocals, [132]=bilinear UV min/max. The original ran a
        // 1195x672 viewport inside a 1196x748 buffer, so the shader's pixel<->uv conversions must see the
        // engine's constrained view rect, not the unscaled buffer rect.
        // UE 5.8: UnscaledViewRect is the final display rect (aspect constrained, letterboxed),
        // UnconstrainedViewRect is the raw buffer size the screen space lookups are normalised against.
        const FIntRect Constrained=View.UnscaledViewRect;
        const FIntRect DispRect=(ViewCBMode()==1)?Rect:(Constrained.Width()>0?Constrained:Rect);
        const FIntRect BufferRect=(ViewCBMode()==1)?Rect:(View.UnconstrainedViewRect.Width()>0?View.UnconstrainedViewRect:Rect);
        const float ViewWidth=FMath::Max(1,DispRect.Width()),ViewHeight=FMath::Max(1,DispRect.Height());
        const float BufferWidth=FMath::Max(1,BufferRect.Width()),BufferHeight=FMath::Max(1,BufferRect.Height());
        ViewCB[129]=FVector4f((float)DispRect.Min.X,(float)DispRect.Min.Y,0,0);
        ViewCB[130]=FVector4f(ViewWidth,ViewHeight,1.0f/ViewWidth,1.0f/ViewHeight);
        ViewCB[131]=FVector4f(BufferWidth,BufferHeight,1.0f/BufferWidth,1.0f/BufferHeight);
        ViewCB[132]=FVector4f(0.5f/BufferWidth,0.5f/BufferHeight,(ViewWidth-0.5f)/BufferWidth,(ViewHeight-0.5f)/BufferHeight);
        {
            static int32 ViewCBLogs=0;
            if(ViewCBLogs<3) {
                ++ViewCBLogs;
                UE_LOG(LogTemp,Display,TEXT("FukaReplay view cb mode=%d raw=%d,%d,%d,%d unconstrained=%d,%d,%d,%d unscaled=%d,%d,%d,%d -> [129]=(%.0f,%.0f) [130]=(%.0f,%.0f,%.6f,%.6f) [131]=(%.0f,%.0f,%.6f,%.6f)"),
                    ViewCBMode(),Rect.Min.X,Rect.Min.Y,Rect.Max.X,Rect.Max.Y,
                    View.UnconstrainedViewRect.Min.X,View.UnconstrainedViewRect.Min.Y,View.UnconstrainedViewRect.Max.X,View.UnconstrainedViewRect.Max.Y,
                    Constrained.Min.X,Constrained.Min.Y,Constrained.Max.X,Constrained.Max.Y,
                    ViewCB[129].X,ViewCB[129].Y,ViewCB[130].X,ViewCB[130].Y,ViewCB[130].Z,ViewCB[130].W,
                    ViewCB[131].X,ViewCB[131].Y,ViewCB[131].Z,ViewCB[131].W);
            }
        }
        ViewCB[136]=FVector4f(0,0,0,1);
        ViewCB[141]=FVector4f(0,View.MaterialTextureMipBias,0,0);
        ViewCB[151]=FVector4f(0,1,1,0);
        ViewCB[156]=FVector4f(1,1,1,1);
        ViewCB[178]=FVector4f(0,1,0,0);
        alignas(16) FVector4f PrimitiveCB[25];FMemory::Memzero(PrimitiveCB,sizeof(PrimitiveCB));
        // Rows 5..24 come from the captured primitive constants; rows 0..4 stay live so the matrix keeps
        // matching the live camera and the actor's current transform.
        if(bPrimCaptured) FMemory::Memcpy(PrimitiveCB,PrimBytes.GetData(),FMath::Min<int32>(PrimBytes.Num(),(int32)sizeof(PrimitiveCB)));
        const FMatrix& World=Proxy->GetLocalToWorld();
        const FMatrix44f Primitive(World);
        FMemory::Memcpy(PrimitiveCB,&Primitive,64);
        const FVector Scale=World.GetScaleVector();
        PrimitiveCB[4]=FVector4f(1.0f/Scale.X,1.0f/Scale.Y,1.0f/Scale.Z,World.Determinant()<0?-1.f:1.f);
        alignas(16) FVector4f ZeroCB[2];FMemory::Memzero(ZeroCB,sizeof(ZeroCB));
        for(int32 Index:SlotIndices) {
            const auto& Section=Geom.Sections[Index];
            const FSlot& Slot=Slots[Index];
            const bool bCapture=bCaptureAny && CaptureSlots.Contains(Index);
            if(!Slot.PS || !Slot.VS) continue;
            if(!Section.PositionBuffer || !Section.IndexBuffer || !Section.TangentBuffer || Section.NumPrimitives==0) {
                UE_LOG(LogTemp,Warning,TEXT("FukaReplay section %d skipped: incomplete geometry buffers"),Index);continue;
            }
            if(Section.TangentFormat!=0) { UE_LOG(LogTemp,Warning,TEXT("FukaReplay section %d skipped: tangent format %d"),Index,Section.TangentFormat);continue; }
            if(!Color.GetColorComponentsSRV() || Color.GetNumVertices()!=Section.TotalVertexCount) { UE_LOG(LogTemp,Warning,TEXT("FukaReplay section %d skipped: color stream does not match the vertex count"),Index);continue; }
            FDraw Draw;
            Draw.Slot=Index;
            Draw.VS=Slot.VS;
            Draw.PS=Slot.PS;
            Draw.MatUB=RHICreateUniformBuffer(Slot.MatBytes.GetData(),Slot.MatLayout,UniformBuffer_SingleFrame);
            Draw.MatCBReg=Slot.MatCBReg;Draw.NumSamp=Slot.NumSamp;
            Draw.ViewUB=RHICreateUniformBuffer(ViewCB,ViewLayout,UniformBuffer_SingleFrame);
            Draw.PrimUB=RHICreateUniformBuffer(PrimitiveCB,PrimitiveLayout,UniformBuffer_SingleFrame);
            Draw.ZeroUB=RHICreateUniformBuffer(ZeroCB,ZeroLayout,UniformBuffer_SingleFrame);
            Draw.UV=Section.UVsBuffer;Draw.Basis=Section.TangentBuffer;Draw.Colors=Color.GetColorComponentsSRV();
            Draw.Positions=Section.PositionBuffer->GetBuffer();Draw.IB=Section.IndexBuffer->GetBuffer();
            Draw.NumVertices=Section.TotalVertexCount;Draw.First=Section.IndexBaseIndex;Draw.Tris=Section.NumPrimitives;
            alignas(16) FUintVector4 VertexFactory(0xffffffffu,Section.UVsChannelCount,0xffffffffu,0u);
            Draw.VFUB=RHICreateUniformBuffer(&VertexFactory,VFLayout,UniformBuffer_SingleFrame);
            // Material textures take their original registers first, the engine environment slots
            // are filled with the remaining dummies.
            TSet<int32> Bound;
            if(bCapture) {
                static int32 PrimLogs=0;
                if(PrimLogs<4) {
                    ++PrimLogs;
                    const uint32* Raw=reinterpret_cast<const uint32*>(PrimitiveCB);
                    UE_LOG(LogTemp,Display,TEXT("FukaReplay section %d capture=1 lightmask=%u row5=(%.4f,%.4f,%.4f,%.4f)"),Index,Raw[24*4+3],PrimitiveCB[5].X,PrimitiveCB[5].Y,PrimitiveCB[5].Z,PrimitiveCB[5].W);
                }
            }
            for(int32 M=0;M<Slot.NumMats;M++) {
                const FFukaTexBind& Bind=Slot.Mats[M];
                Bound.Add(Bind.T);
                if(Bind.Kind==EFukaTexKind::Buf) { Draw.Buffers.Emplace(Bind.T,ResolveBuffer(Bind.T));Draw.TexDesc.Add(FString::Printf(TEXT("t%d=buf%s"),Bind.T,ResolveBuffer(Bind.T)==NullBuffer?TEXT(""):TEXT("(capture)")));continue; }
                Draw.Textures.Emplace(Bind.T,Resolve(Bind,Cmd,bCapture));
                Draw.TexDesc.Add(FString::Printf(TEXT("t%d=%s%s"),Bind.T,Bind.File?Bind.File:TEXT("?"),(bCapture&&CaptureTex.Contains(Bind.T))?TEXT("(cap)"):TEXT("")));
            }
            for(int32 D=0;D<Slot.NumDefs;D++) {
                const FFukaTexBind& Bind=Slot.Defs[D];
                if(Bound.Contains(Bind.T)) continue;
                if(Bind.Kind==EFukaTexKind::Buf) { Draw.Buffers.Emplace(Bind.T,ResolveBuffer(Bind.T));Draw.TexDesc.Add(FString::Printf(TEXT("t%d=buf%s"),Bind.T,ResolveBuffer(Bind.T)==NullBuffer?TEXT(""):TEXT("(capture)")));continue; }
                Draw.Textures.Emplace(Bind.T,Resolve(Bind,Cmd,bCapture));
                Draw.TexDesc.Add(FString::Printf(TEXT("t%d=%s%s"),Bind.T,Bind.File?Bind.File:TEXT("?"),(bCapture&&CaptureTex.Contains(Bind.T))?TEXT("(cap)"):TEXT("")));
            }
            Out.Add(MoveTemp(Draw));
        }
    }

    // Rasterizer culling of the replayed colour passes. The packaged original uses separate PSOs for
    // the depth prepass (CULL_FRONT) and the colour pass (CULL_BACK); the reference D3D12 project is
    // left handed, so its CULL_BACK maps to CM_CCW here and CM_CW would show the far interior wall.
    // Kept switchable so the candidate states can be compared from one binary: 0=CW 1=CCW 2=None.
    // Audit and optional sanitizing of the captured float constants. The capture stores packed bit
    // fields that read as NaN when interpreted as float, so counts are reported instead of trusting a
    // blanket scan; -OriginalFukaSanitize=1 then replaces NaN with 0 and Inf with a finite maximum.
    static bool SanitizeEnabled() {
        static const bool bEnabled=[](){
            FString Text;
            if(!FParse::Value(FCommandLine::Get(),TEXT("OriginalFukaSanitize="),Text)) return false;
            return FCString::Atoi(*Text)!=0;
        }();
        return bEnabled;
    }
    static int32 SanitizeFloats(float* Data,int32 Count) {
        const bool bSanitize=SanitizeEnabled();
        int32 Replaced=0;
        for(int32 Index=0;Index<Count;Index++) {
            float& Value=Data[Index];
            if(FMath::IsNaN(Value)) { if(bSanitize) Value=0.0f; ++Replaced; }
            else if(!FMath::IsFinite(Value)) { if(bSanitize) Value=Value>0.0f?3.402823466e38f:-3.402823466e38f; ++Replaced; }
        }
        return Replaced;
    }

    static int32 CullMode() {
        static const int32 Mode=[](){
            FString Text;
            if(!FParse::Value(FCommandLine::Get(),TEXT("OriginalFukaCull="),Text)) return 0;
            return FCString::Atoi(*Text);
        }();
        return Mode;
    }

    // View constant buffer convention for the pixel based lookups (AO, light clusters).
    // 0 = capture convention (constrained view rect for [130], buffer rect for [131]),
    // 1 = legacy behaviour that fed the unscaled rect into both rows.
    static int32 ViewCBMode() {
        static const int32 Mode=[](){
            FString Text;
            if(!FParse::Value(FCommandLine::Get(),TEXT("OriginalFukaViewCB="),Text)) return 0;
            return FCString::Atoi(*Text);
        }();
        return Mode;
    }

    void AddPass(FRDGBuilder& Graph,FRDGTextureRef Target,FRDGTextureRef Depth,const FIntRect& Rect,const TArray<FDraw>& Draws,
        ERenderTargetLoadAction LoadAction,bool bBlendOver,const TCHAR* EventName,bool bIgnoreDepth=false) {
        if(Draws.Num()==0) return;
        auto* Parameters=Graph.AllocParameters<FFukaReplayPassParameters>();
        Parameters->RenderTargets[0]=FRenderTargetBinding(Target,LoadAction);
        Parameters->RenderTargets.DepthStencil=FDepthStencilBinding(Depth,ERenderTargetLoadAction::ELoad,ERenderTargetLoadAction::ENoAction,FExclusiveDepthStencil::DepthRead_StencilNop);
        FVertexDeclarationRHIRef LocalDeclaration=Declaration;
        FSamplerStateRHIRef LocalSampler=Sampler;
        FUniformBufferRHIRef LocalForward=ForwardUB;
        // Describe the pass we actually render with: RDG bound exactly one colour target and the
        // scene depth, so the PSO initializer states that explicitly instead of inheriting the
        // command list's cached target count.
        const EPixelFormat TargetFormat=Target->Desc.Format;
        const ETextureCreateFlags TargetFlags=Target->Desc.Flags;
        const EPixelFormat TargetDepthFormat=Depth->Desc.Format;
        const ETextureCreateFlags TargetDepthFlags=Depth->Desc.Flags;
        Graph.AddPass(RDG_EVENT_NAME("%s",EventName),Parameters,ERDGPassFlags::Raster,
            [Draws,LocalDeclaration,LocalSampler,LocalForward,Rect,bBlendOver,bIgnoreDepth,TargetFormat,TargetFlags,TargetDepthFormat,TargetDepthFlags](FRHICommandList& Cmd) {
            const int32 Cull=CullMode();
            FRasterizerStateRHIRef RasterizerState=Cull==1
                ?TStaticRasterizerState<FM_Solid,CM_CCW>::GetRHI()
                :Cull==2?TStaticRasterizerState<FM_Solid,CM_None>::GetRHI():TStaticRasterizerState<FM_Solid,CM_CW>::GetRHI();
            for(const FDraw& Draw:Draws) {
                FGraphicsPipelineStateInitializer State;Cmd.ApplyCachedRenderTargets(State);
                State.RenderTargetsEnabled=1;
                State.RenderTargetFormats[0]=UE_PIXELFORMAT_TO_UINT8(TargetFormat);
                State.RenderTargetFlags[0]=TargetFlags;
                for(int32 Index=1;Index<MaxSimultaneousRenderTargets;Index++) State.RenderTargetFormats[Index]=UE_PIXELFORMAT_TO_UINT8(PF_Unknown);
                State.DepthStencilTargetFormat=TargetDepthFormat;
                State.DepthStencilTargetFlag=TargetDepthFlags;
                State.NumSamples=1;
                State.PrimitiveType=PT_TriangleList;
                State.RasterizerState=RasterizerState;
                State.BlendState=bBlendOver
                    ?TStaticBlendState<CW_RGBA,BO_Add,BF_One,BF_InverseSourceAlpha,BO_Add,BF_One,BF_InverseSourceAlpha>::GetRHI()
                    :TStaticBlendState<>::GetRHI();
                State.DepthStencilState=bIgnoreDepth
                    ?TStaticDepthStencilState<false,CF_Always>::GetRHI()
                    :TStaticDepthStencilState<false,CF_GreaterEqual>::GetRHI();
                State.BoundShaderState.VertexDeclarationRHI=LocalDeclaration;
                State.BoundShaderState.VertexShaderRHI=Draw.VS;
                State.BoundShaderState.PixelShaderRHI=Draw.PS;
                SetGraphicsPipelineState(Cmd,State,0,EApplyRendertargetOption::DoNothing);
                auto& Vertex=Cmd.GetScratchShaderParameters();
                Vertex.SetShaderUniformBuffer(0,Draw.ViewUB);
                Vertex.SetShaderUniformBuffer(1,Draw.PrimUB);
                Vertex.SetShaderUniformBuffer(2,Draw.VFUB);
                Vertex.SetShaderResourceViewParameter(0,Draw.UV);
                Vertex.SetShaderResourceViewParameter(1,Draw.Basis);
                Vertex.SetShaderResourceViewParameter(2,Draw.Colors);
                Cmd.SetBatchedShaderParameters(Draw.VS,Vertex);
                auto& Pixel=Cmd.GetScratchShaderParameters();
                Pixel.SetShaderUniformBuffer(0,Draw.ViewUB);
                Pixel.SetShaderUniformBuffer(1,Draw.PrimUB);
                Pixel.SetShaderUniformBuffer(2,LocalForward);
                Pixel.SetShaderUniformBuffer(3,Draw.MatCBReg==3?Draw.MatUB:Draw.ZeroUB);
                if(Draw.MatCBReg==4) Pixel.SetShaderUniformBuffer(4,Draw.MatUB);
                for(const auto& Texture:Draw.Textures) Pixel.SetShaderTexture(Texture.Key,Texture.Value);
                for(const auto& Buffer:Draw.Buffers) Pixel.SetShaderResourceViewParameter(Buffer.Key,Buffer.Value);
                for(int32 Index=0;Index<Draw.NumSamp;Index++) Pixel.SetShaderSampler(Index,LocalSampler);
                Cmd.SetBatchedShaderParameters(Draw.PS,Pixel);
                Cmd.SetViewport(Rect.Min.X,Rect.Min.Y,0,Rect.Max.X,Rect.Max.Y,1);
                Cmd.SetStreamSource(0,Draw.Positions,0);
                Cmd.DrawIndexedPrimitive(Draw.IB,0,0,Draw.NumVertices,Draw.First,Draw.Tris,1);
            }
        });
    }

    // Replays every original section pass for each matched actor instance into one accumulation:
    // the level holds two instances of the same mesh, so both contribute to the same target.
    FRDGTextureRef AddAccumulation(FRDGBuilder& Graph,const FSceneView& View,const TArray<FSkeletalMeshSceneProxy*>& Proxies,
        const TArray<FCachedGeometry>& Geoms,FRDGTextureRef Depth,const FIntRect& Rect,bool bVerbose) {
        TArray<int32> All;
        for(int32 Index=0;Index<14;Index++) if(!Muted.IsValidIndex(Index) || !Muted[Index]) All.Add(Index);
        if(All.Num()<14) UE_LOG(LogTemp,Display,TEXT("FukaReplay accumulation skips %d muted sections of 14"),14-All.Num());
        TArray<FDraw> Draws;
        for(int32 Instance=0;Instance<Proxies.Num() && Instance<Geoms.Num();Instance++) {
            const int32 Before=Draws.Num();
            Prepare(Graph.RHICmdList,View,Proxies[Instance],Geoms[Instance],Rect,All,Draws);
            // Per actor rather than per section: the level holds the plain and the _Clip instance and a
            // missing or clipped instance has to be readable from the log.
            UE_LOG(LogTemp,Display,TEXT("FukaReplay accum i%d actor=%s sections=%d"),Instance,ActorNames.IsValidIndex(Instance)?*ActorNames[Instance]:TEXT("?"),Draws.Num()-Before);
        }
        if(Draws.Num()==0) { UE_LOG(LogTemp,Warning,TEXT("FukaReplay has no drawable section")); return nullptr; }
        if(bVerbose) for(const FDraw& Draw:Draws) {
            FString Names;for(const FString& Name:Draw.TexDesc) Names+=Name+TEXT(" ");
            UE_LOG(LogTemp,Display,TEXT("FukaReplay diag slot %d matcb=%d texture %s"),Draw.Slot,Draw.MatCBReg,*Names);
        }
        auto Desc=FRDGTextureDesc::Create2D(Depth->Desc.Extent,PF_FloatRGBA,FClearValueBinding::Transparent,TexCreate_RenderTargetable|TexCreate_ShaderResource);
        auto* Accum=Graph.CreateTexture(Desc,TEXT("OriginalFuka.Accumulation"));
        // The accumulated sections never depth test against the scene depth: the engine depth belongs to
        // the grey stand-in character, which sits in front of the original sections almost everywhere.
        // The layer stack is therefore kept in the original PS order (see D13 in degradations.md).
        AddPass(Graph,Accum,Depth,Rect,Draws,ERenderTargetLoadAction::EClear,true,TEXT("OriginalFuka.SectionReplay"),true);
        UE_LOG(LogTemp,Display,TEXT("FukaReplay drew %d of %d original section color passes (%d instances, %d sections each) into %dx%d, depth test off"),Draws.Num(),Proxies.Num()*All.Num(),Proxies.Num(),All.Num(),Depth->Desc.Extent.X,Depth->Desc.Extent.Y);
        return Accum;
    }

    static void Measure(const TArray<FFloat16Color>& Values,int32& Covered,double& MeanR,double& MeanG,double& MeanB,
        double& MaxR,double& MaxG,double& MaxB,double& MeanA) {
        double SumR=0,SumG=0,SumB=0,SumA=0;
        for(const FFloat16Color& Value:Values) {
            const double A=Value.A.GetFloat();
            if(A<=0.5f) continue;
            const double R=Value.R.GetFloat(),G=Value.G.GetFloat(),B=Value.B.GetFloat();
            ++Covered;SumR+=R;SumG+=G;SumB+=B;SumA+=A;
            MaxR=FMath::Max(MaxR,R);MaxG=FMath::Max(MaxG,G);MaxB=FMath::Max(MaxB,B);
        }
        if(Covered) {MeanR=SumR/Covered;MeanG=SumG/Covered;MeanB=SumB/Covered;MeanA=SumA/Covered;}
    }

    // Diagnostics: every section is drawn alone into a cleared target so its own coverage, colour and
    // alpha can be measured, and optionally again with depth testing disabled, which separates depth
    // rejection from a pixel shader that discards everything.
    void AddCoverage(FRDGBuilder& Graph,const FSceneView& View,const TArray<FSkeletalMeshSceneProxy*>& Proxies,
        const TArray<FCachedGeometry>& Geoms,FRDGTextureRef Depth,const FIntRect& Rect,const FString& Base,bool bSaveFiles,bool bCompareDepth) {
        auto TargetDesc=FRDGTextureDesc::Create2D(Depth->Desc.Extent,PF_FloatRGBA,FClearValueBinding::Transparent,TexCreate_RenderTargetable|TexCreate_ShaderResource);
        auto* Target=Graph.CreateTexture(TargetDesc,TEXT("OriginalFuka.SectionCoverageTarget"));
        auto* NoDepth=Graph.CreateTexture(TargetDesc,TEXT("OriginalFuka.SectionCoverageNoDepth"));
        // Per instance/slot record for -FukaSurfaceSlotActors: the R3 report groups the same numbers the
        // diagnostic log prints, so a consumer does not have to parse the log.
        struct FSlotReport {
            int32 Instance=0;int32 Slot=0;FString Actor;FString Material;int32 UV=0;FString Textures;
            int32 Coverage=-1;int32 CoverageNoDepth=-1;
            double Mean[3]={0.0,0.0,0.0};double Max[3]={0.0,0.0,0.0};double Alpha=0.0;
        };
        TSharedPtr<TMap<int32,FSlotReport>> Report=MakeShared<TMap<int32,FSlotReport>>();
        for(int32 Instance=0;Instance<Proxies.Num() && Instance<Geoms.Num();Instance++)
        for(int32 Index=0;Index<14;Index++) {
            const FString Actor=ActorNames.IsValidIndex(Instance)?ActorNames[Instance]:FString(TEXT("?"));
            if(Muted.IsValidIndex(Index) && Muted[Index]) {
                UE_LOG(LogTemp,Display,TEXT("FukaReplay diag i%d s%d muted, section not drawn actor=%s"),Instance,Index,*Actor);
                continue;
            }
            const FString Material=(InstanceMaterials.IsValidIndex(Instance) && InstanceMaterials[Instance].IsValidIndex(Index))?InstanceMaterials[Instance][Index]:FString(TEXT("?"));
            TArray<int32> One;One.Add(Index);
            TArray<FDraw> Draws;Prepare(Graph.RHICmdList,View,Proxies[Instance],Geoms[Instance],Rect,One,Draws);
            if(Draws.Num()==0) { UE_LOG(LogTemp,Display,TEXT("FukaReplay diag i%d s%d coverage 0 pixels (not drawable) actor=%s"),Instance,Index,*Actor);continue; }
            FString Names;
            for(const FString& Name:Draws[0].TexDesc) Names+=Name+TEXT(" ");
            const int32 UV=Geoms[Instance].Sections[Index].UVsChannelCount;
            auto Readback=[&Graph,Rect,Base,bSaveFiles,Instance,Index,Actor,Material,Report](FRDGTextureRef Tex,const TCHAR* Tag,const FString& Names,int32 UV) {
                FString Label=Tag;
                AddReadbackTexturePass(Graph,RDG_EVENT_NAME("OriginalFuka.ReadSectionCoverage"),Tex,[Tex,Rect,Base,bSaveFiles,Instance,Index,Label,Names,UV,Actor,Material,Report](FRHICommandListImmediate& Cmd){
                    TArray<FFloat16Color> Values;
                    Cmd.ReadSurfaceFloatData(Tex->GetRHI(),Rect,Values,(ECubeFace)0,0,0);
                    int32 Covered=0;double MeanR=0,MeanG=0,MeanB=0,MaxR=0,MaxG=0,MaxB=0,MeanA=0;
                    Measure(Values,Covered,MeanR,MeanG,MeanB,MaxR,MaxG,MaxB,MeanA);
                    // Separate a genuine zero from a NaN that a later clamp turned into black.
                    int32 NaNCount=0,InfCount=0,ZeroCount=0,FiniteCount=0;
                    for(const FFloat16Color& Value:Values) {
                        if(Value.A.GetFloat()<=0.5f) continue;
                        const float R=Value.R.GetFloat(),G=Value.G.GetFloat(),B=Value.B.GetFloat();
                        const bool bAnyNaN=FMath::IsNaN(R)||FMath::IsNaN(G)||FMath::IsNaN(B);
                        const bool bAnyInf=!FMath::IsFinite(R)||!FMath::IsFinite(G)||!FMath::IsFinite(B);
                        if(bAnyNaN) ++NaNCount; else if(bAnyInf) ++InfCount;
                        else if(R==0.0f&&G==0.0f&&B==0.0f) ++ZeroCount; else ++FiniteCount;
                    }
                    if(bSaveFiles) FFileHelper::SaveArrayToFile(TArrayView<const uint8>((const uint8*)Values.GetData(),Values.Num()*sizeof(FFloat16Color)),*(Base+FString::Printf(TEXT("-s%02d-i%d-%s.rgba16f"),Index,Instance,*Label)));
                    UE_LOG(LogTemp,Display,TEXT("FukaReplay diag i%d s%d %s uv=%d coverage=%d mean=(%.4f,%.4f,%.4f) max=(%.4f,%.4f,%.4f) alpha=%.4f nan=%d inf=%d zero=%d finite=%d tex=%s actor=%s material=%s"),Instance,Index,*Label,UV,Covered,MeanR,MeanG,MeanB,MaxR,MaxG,MaxB,MeanA,NaNCount,InfCount,ZeroCount,FiniteCount,*Names,*Actor,*Material);
                    if(Report.IsValid()) {
                        FSlotReport& Entry=Report->FindOrAdd(Instance*14+Index);
                        Entry.Instance=Instance;Entry.Slot=Index;Entry.Actor=Actor;Entry.Material=Material;Entry.UV=UV;Entry.Textures=Names;
                        if(Label==TEXT("depth")) {
                            Entry.Coverage=Covered;Entry.Mean[0]=MeanR;Entry.Mean[1]=MeanG;Entry.Mean[2]=MeanB;
                            Entry.Max[0]=MaxR;Entry.Max[1]=MaxG;Entry.Max[2]=MaxB;Entry.Alpha=MeanA;
                        } else Entry.CoverageNoDepth=Covered;
                    }
                });
            };
            AddPass(Graph,Target,Depth,Rect,Draws,ERenderTargetLoadAction::EClear,false,TEXT("OriginalFuka.SectionCoverage"),false);
            Readback(Target,TEXT("depth"),Names,UV);
            if(bCompareDepth) {
                AddPass(Graph,NoDepth,Depth,Rect,Draws,ERenderTargetLoadAction::EClear,false,TEXT("OriginalFuka.SectionCoverageNoDepth"),true);
                Readback(NoDepth,TEXT("nodepth"),Names,UV);
            }
        }
        // The report is written by a final readback pass: readback passes execute in submission order, so
        // the collected map is complete by the time this one runs, and it never touches the game thread.
        if(!SlotActorsPath.IsEmpty()) {
            const TSharedPtr<TMap<int32,FSlotReport>> Collected=Report;
            const FString Path=SlotActorsPath;
            const TArray<FString> DrawActors=ActorNames;
            const TArray<TArray<FString>> Materials=InstanceMaterials;
            const TArray<FString> Inventory=SkeletalInventory;
            const int32 Scanned=ScannedActors;
            const double Seconds=ReportTime;
            const FIntPoint Extent=ReportExtent;
            AddReadbackTexturePass(Graph,RDG_EVENT_NAME("OriginalFuka.WriteSlotActors"),Target,
                [Collected,Path,DrawActors,Materials,Inventory,Scanned,Seconds,Extent](FRHICommandListImmediate&){
                auto Join=[&](const TArray<FString>& In) {
                    FString Out;
                    for(int32 Index=0;Index<In.Num();Index++) {
                        if(Index) Out+=TEXT(", ");
                        Out+=FString::Printf(TEXT("\"%s\""),*In[Index]);
                    }
                    return Out;
                };
                bool bClip=false;
                for(const FString& Name:DrawActors) if(Name.Contains(TEXT("_Clip"))) bClip=true;
                FString Json=TEXT("{\n");
                Json+=TEXT("  \"source\": \"OriginalFukaSurface\",\n");
                Json+=FString::Printf(TEXT("  \"sequenceSeconds\": %.6f,\n"),Seconds);
                Json+=FString::Printf(TEXT("  \"rect\": [%d, %d],\n"),Extent.X,Extent.Y);
                Json+=FString::Printf(TEXT("  \"scannedFukaActors\": %d,\n"),Scanned);
                Json+=FString::Printf(TEXT("  \"clipInDrawList\": %s,\n"),bClip?TEXT("true"):TEXT("false"));
                Json+=FString::Printf(TEXT("  \"drawList\": [%s],\n"),*Join(DrawActors));
                Json+=FString::Printf(TEXT("  \"skeletalActors\": [%s],\n"),*Join(Inventory));
                Json+=TEXT("  \"instances\": [\n");
                TArray<int32> Instances;
                for(const TPair<int32,FSlotReport>& Pair:*Collected) if(!Instances.Contains(Pair.Value.Instance)) Instances.Add(Pair.Value.Instance);
                Instances.Sort();
                for(int32 InstanceIndex=0;InstanceIndex<Instances.Num();InstanceIndex++) {
                    const int32 Inst=Instances[InstanceIndex];
                    if(InstanceIndex) Json+=TEXT(",\n");
                    const TArray<FString>* Names=Materials.IsValidIndex(Inst)?&Materials[Inst]:nullptr;
                    Json+=FString::Printf(TEXT("    {\n      \"index\": %d,\n      \"actor\": \"%s\",\n      \"materials\": [%s],\n      \"sections\": [\n"),
                        Inst,DrawActors.IsValidIndex(Inst)?*DrawActors[Inst]:TEXT("?"),Names?*Join(*Names):TEXT(""));
                    TArray<int32> Slots;
                    for(const TPair<int32,FSlotReport>& Pair:*Collected) if(Pair.Value.Instance==Inst) Slots.Add(Pair.Value.Slot);
                    Slots.Sort();
                    for(int32 SlotIndex=0;SlotIndex<Slots.Num();SlotIndex++) {
                        const FSlotReport& Entry=Collected->FindChecked(Inst*14+Slots[SlotIndex]);
                        if(SlotIndex) Json+=TEXT(",\n");
                        Json+=FString::Printf(TEXT("        {\"slot\": %d, \"material\": \"%s\", \"uv\": %d, \"textures\": \"%s\", \"coverage\": %d, \"coverageNoDepth\": %d, \"mean\": [%.4f, %.4f, %.4f], \"max\": [%.4f, %.4f, %.4f], \"alpha\": %.4f}"),
                            Entry.Slot,*Entry.Material,Entry.UV,*Entry.Textures,Entry.Coverage,Entry.CoverageNoDepth,
                            Entry.Mean[0],Entry.Mean[1],Entry.Mean[2],Entry.Max[0],Entry.Max[1],Entry.Max[2],Entry.Alpha);
                    }
                    Json+=TEXT("\n      ]\n    }");
                }
                Json+=TEXT("\n  ]\n}\n");
                FFileHelper::SaveStringToFile(Json,*Path);
                UE_LOG(LogTemp,Display,TEXT("FukaReplay slot actors report written to %s (%d instances, %d sections)"),*Path,Instances.Num(),Collected->Num());
            });
        }
    }

    // Premultiplied "over" composite of the accumulated character layers into a fresh scene colour
    // sized texture. The result is returned to the view extension, which injects it into the post
    // processing chain so it also reaches the image the viewport presents and the screenshot reads.
    FRDGTextureRef Composite(FRDGBuilder& Graph,const FSceneView& View,FRDGTextureRef SceneColor,FRDGTextureRef Accum,const FIntRect& Rect) {
        if(!SceneColor || !Accum) return nullptr;
        auto* Copy=Graph.CreateTexture(SceneColor->Desc,TEXT("OriginalFuka.SceneCopy"));
        AddCopyTexturePass(Graph,SceneColor,Copy);
        auto Desc=FRDGTextureDesc::Create2D(SceneColor->Desc.Extent,PF_FloatRGBA,FClearValueBinding::Black,
            TexCreate_RenderTargetable|TexCreate_ShaderResource);
        auto* Out=Graph.CreateTexture(Desc,TEXT("OriginalFuka.Composite"));
        auto* Parameters=Graph.AllocParameters<FFukaCompositePS::FParameters>();
        Parameters->SceneCopy=Copy;
        Parameters->Accum=Accum;
        Parameters->RenderTargets[0]=FRenderTargetBinding(Out,ERenderTargetLoadAction::EClear);
        auto* ShaderMap=GetGlobalShaderMap(View.GetFeatureLevel());
        TShaderMapRef<FFukaCompositePS> PixelShader(ShaderMap);
        FPixelShaderUtils::AddFullscreenPass(Graph,ShaderMap,RDG_EVENT_NAME("OriginalFuka.CompositeSceneColor"),
            PixelShader,Parameters,Rect,TStaticBlendState<>::GetRHI(),
            TStaticRasterizerState<FM_Solid,CM_CCW>::GetRHI(),TStaticDepthStencilState<false,CF_Always>::GetRHI());
        return Out;
    }

    // Reads back the final display target (ViewFamilyTexture, i.e. what the viewport presents and
    // what the screenshot path reads) so the replay can be judged without the screenshot pipeline.
    void SaveFinal(FRDGBuilder& Graph,FRDGTextureRef Final,const FIntRect& Rect,const FString& File) {
        if(!Final) {UE_LOG(LogTemp,Warning,TEXT("FukaReplay final target unavailable"));return;}
        AddReadbackTexturePass(Graph,RDG_EVENT_NAME("OriginalFuka.ReadFinal"),Final,[Final,Rect,File](FRHICommandListImmediate& Cmd){
            TArray<FColor> Values;
            Cmd.ReadSurfaceData(Final->GetRHI(),Rect,Values,FReadSurfaceDataFlags(RCM_UNorm));
            const int32 Expected=Rect.Width()*Rect.Height();
            if(Values.Num()!=Expected) {UE_LOG(LogTemp,Warning,TEXT("FukaReplay final readback returned %d pixels, expected %d"),Values.Num(),Expected);return;}
            FFileHelper::SaveArrayToFile(TArrayView<const uint8>((const uint8*)Values.GetData(),Values.Num()*sizeof(FColor)),*File);
            int32 White=0;double Mean=0;
            for(const FColor& C:Values) {White+=(C.R>250&&C.G>250&&C.B>250);Mean+=(C.R+C.G+C.B)/3.0;}
            UE_LOG(LogTemp,Display,TEXT("FukaReplay final display image %dx%d mean=%.2f white_pixels=%d -> %s"),Rect.Width(),Rect.Height(),Mean/Values.Num(),White,*File);
        });
    }
};
