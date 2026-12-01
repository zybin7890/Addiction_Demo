#include "Rendering/SkeletalMeshRenderData.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "SkeletalRenderPublic.h"

class FG954Surface {
    FVertexShaderRHIRef VS;
    FPixelShaderRHIRef PS;
    FVertexDeclarationRHIRef Declaration;
    FUniformBufferLayoutRHIRef ViewLayout,PrimitiveLayout,VFLayout;
    bool Initialize() {
        if(VS && PS) return true;
        FString Dir=IPluginManager::Get().FindPlugin(TEXT("OriginalFukaSurface"))->GetBaseDir()/TEXT("Resources");
        auto Read=[&](const TCHAR* File,int32 NumCB,int32 NumSRV,int32 NumSampler,auto Make) {
            TArray<uint8> Raw;check(FFileHelper::LoadFileToArray(Raw,*(Dir/File)));
            FShaderCode Code;FShaderResourceTable Table{};
            {FMemoryWriter Ar(Code.GetWriteAccess());Ar<<Table;}
            Code.GetWriteAccess().Append(Raw);
            FShaderCodePackedResourceCounts Counts{};Counts.NumCBs=NumCB;Counts.NumSRVs=NumSRV;Counts.NumSamplers=NumSampler;
            Code.AddOptionalData(Counts);
            auto Shader=Make(FRHICreateShaderDesc(Code.GetReadView()));
            check(Shader);Shader->SetHash(FShaderHash(FXxHash64::HashBuffer(Raw.GetData(),Raw.Num())));
            return Shader;
        };
        VS=Read(TEXT("G954.vs.dxbc"),3,3,0,[](const auto& D){return RHICreateVertexShader(D);});
        PS=Read(TEXT("G954-T22.ps.dxbc"),1,23,8,[](const auto& D){return RHICreatePixelShader(D);});
        FVertexDeclarationElementList E;E.Add(FVertexElement(0,0,VET_Float3,0,12));
        Declaration=PipelineStateCache::GetOrCreateVertexDeclaration(E);
        ViewLayout=RHICreateUniformBufferLayout(FRHIUniformBufferLayoutInitializer(TEXT("Fuka.G954.ViewPrefix"),142*16));
        PrimitiveLayout=RHICreateUniformBufferLayout(FRHIUniformBufferLayoutInitializer(TEXT("Fuka.G954.PrimitivePrefix"),5*16));
        VFLayout=RHICreateUniformBufferLayout(FRHIUniformBufferLayoutInitializer(TEXT("Fuka.G954.VertexFactory"),16));
        return true;
    }
public:
    FRDGTextureRef Add(FRDGBuilder& Graph,const FSceneView& View,FSkeletalMeshSceneProxy* Proxy,
        const FCachedGeometry& Geom,FRDGTextureRef Depth,const FIntRect& Rect,FRHITexture* Texture,FRHISamplerState* Sampler) {
        const auto& S=Geom.Sections[11];
        const auto& RenderData=Proxy->GetMeshObject()->GetSkeletalMeshRenderData().LODRenderData[Geom.LODIndex];
        const auto& Color=RenderData.StaticVertexBuffers.ColorVertexBuffer;
        if(!S.TangentBuffer || S.TangentFormat!=0 || Color.GetNumVertices()!=S.TotalVertexCount || !Color.GetColorComponentsSRV()) return nullptr;
        if(!Initialize()) return nullptr;
        alignas(16) FVector4f ViewCB[142];FMemory::Memzero(ViewCB,sizeof(ViewCB));
        FMatrix44f VP(View.ViewMatrices.GetTranslatedWorldToClip());
        FMemory::Memcpy(ViewCB,&VP,64);
        ViewCB[70]=FVector4f(FVector3f(View.ViewMatrices.GetPreViewTranslation()),0);
        ViewCB[141].Y=View.MaterialTextureMipBias;
        alignas(16) FVector4f PrimitiveCB[5];
        const FMatrix& World=Proxy->GetLocalToWorld();
        FMatrix44f Primitive(World);FMemory::Memcpy(PrimitiveCB,&Primitive,64);
        FVector Scale=World.GetScaleVector();
        PrimitiveCB[4]=FVector4f(1.0f/Scale.X,1.0f/Scale.Y,1.0f/Scale.Z,World.Determinant()<0?-1.f:1.f);
        alignas(16) FUintVector4 VF(0xffffffffu,S.UVsChannelCount,0xffffffffu,0u);
        auto ViewUB=RHICreateUniformBuffer(ViewCB,ViewLayout,UniformBuffer_SingleFrame);
        auto PrimUB=RHICreateUniformBuffer(PrimitiveCB,PrimitiveLayout,UniformBuffer_SingleFrame);
        auto VFUB=RHICreateUniformBuffer(&VF,VFLayout,UniformBuffer_SingleFrame);
        auto Desc=FRDGTextureDesc::Create2D(Depth->Desc.Extent,PF_FloatRGBA,FClearValueBinding::Transparent,TexCreate_RenderTargetable|TexCreate_ShaderResource);
        auto* Out=Graph.CreateTexture(Desc,TEXT("OriginalFuka.NativeVS.T22"));
        auto* P=Graph.AllocParameters<FFukaOriginalDepthParameters>();
        P->RenderTargets[0]=FRenderTargetBinding(Out,ERenderTargetLoadAction::EClear);
        P->RenderTargets.DepthStencil=FDepthStencilBinding(Depth,ERenderTargetLoadAction::ELoad,ERenderTargetLoadAction::ENoAction,FExclusiveDepthStencil::DepthRead_StencilNop);
        FShaderResourceViewRHIRef UV=S.UVsBuffer,Basis=S.TangentBuffer,Colors=Color.GetColorComponentsSRV();
        FBufferRHIRef Positions=S.PositionBuffer->GetBuffer(),IB=S.IndexBuffer->GetBuffer();
        Graph.AddPass(RDG_EVENT_NAME("OriginalFuka.NativeG954VS.T22"),P,ERDGPassFlags::Raster,
            [this,UV,Basis,Colors,Positions,IB,Tex=FTextureRHIRef(Texture),Samp=FSamplerStateRHIRef(Sampler),ViewUB,PrimUB,VFUB,Rect,Count=S.TotalVertexCount,First=S.IndexBaseIndex,Tris=S.NumPrimitives](FRHICommandList& Cmd){
                FGraphicsPipelineStateInitializer State;Cmd.ApplyCachedRenderTargets(State);
                State.PrimitiveType=PT_TriangleList;State.RasterizerState=TStaticRasterizerState<FM_Solid,CM_CW>::GetRHI();State.BlendState=TStaticBlendState<>::GetRHI();
                State.DepthStencilState=TStaticDepthStencilState<false,CF_GreaterEqual>::GetRHI();
                State.BoundShaderState.VertexDeclarationRHI=Declaration;State.BoundShaderState.VertexShaderRHI=VS;State.BoundShaderState.PixelShaderRHI=PS;
                SetGraphicsPipelineState(Cmd,State,0);
                auto& V=Cmd.GetScratchShaderParameters();
                V.SetShaderUniformBuffer(0,ViewUB);V.SetShaderUniformBuffer(1,PrimUB);V.SetShaderUniformBuffer(2,VFUB);
                V.SetShaderResourceViewParameter(0,UV);V.SetShaderResourceViewParameter(1,Basis);V.SetShaderResourceViewParameter(2,Colors);
                Cmd.SetBatchedShaderParameters(VS,V);
                auto& F=Cmd.GetScratchShaderParameters();
                F.SetShaderUniformBuffer(0,ViewUB);F.SetShaderTexture(22,Tex);F.SetShaderSampler(7,Samp);Cmd.SetBatchedShaderParameters(PS,F);
                Cmd.SetViewport(Rect.Min.X,Rect.Min.Y,0,Rect.Max.X,Rect.Max.Y,1);Cmd.SetStreamSource(0,Positions,0);
                Cmd.DrawIndexedPrimitive(IB,0,0,Count,First,Tris,1);
            });
        return Out;
    }
};
