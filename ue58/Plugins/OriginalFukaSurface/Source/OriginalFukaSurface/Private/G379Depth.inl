#include "PixelShaderUtils.h"
#include "RHIUniformBufferLayoutInitializer.h"
#include "Serialization/MemoryWriter.h"
#include "Misc/SecureHash.h"

class FFukaDepthReadPS : public FGlobalShader {
    DECLARE_GLOBAL_SHADER(FFukaDepthReadPS);
    SHADER_USE_PARAMETER_STRUCT(FFukaDepthReadPS,FGlobalShader);
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters,)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>,FaceDepth)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>,LiveSceneDepth)
        RENDER_TARGET_BINDING_SLOTS()
    END_SHADER_PARAMETER_STRUCT()
};
IMPLEMENT_GLOBAL_SHADER(FFukaDepthReadPS,"/FukaSurface/FukaSurface.usf","ReadDepthPS",SF_Pixel);
BEGIN_SHADER_PARAMETER_STRUCT(FFukaOriginalDepthParameters,)
    RENDER_TARGET_BINDING_SLOTS()
END_SHADER_PARAMETER_STRUCT()

// Original G379 is a DXBC-only position VS. No pixel shader, texture, or lighting input is required.
class FG379Depth {
    FVertexShaderRHIRef VS;
    FVertexDeclarationRHIRef Declaration;
    FUniformBufferLayoutRHIRef ViewLayout,PrimitiveLayout;
public:
    FRDGTextureRef Add(FRDGBuilder& Graph, const FSceneView& View, const FMatrix& World,
        const FCachedGeometry& Geometry, const FIntRect& Rect, FRDGTextureRef SceneDepth) {
        if(!VS) {
            const FString Path=IPluginManager::Get().FindPlugin(TEXT("OriginalFukaSurface"))->GetBaseDir()/TEXT("Resources/G379.vs.dxbc");
            TArray<uint8> Dx; if(!FFileHelper::LoadFileToArray(Dx,*Path) || Dx.Num()!=596) return nullptr;
            FShaderCode Code;
            FShaderResourceTable Table{};
            {FMemoryWriter Ar(Code.GetWriteAccess());Ar<<Table;}
            Code.GetWriteAccess().Append(Dx);
            FShaderCodePackedResourceCounts Counts{};Counts.NumCBs=2;
            Code.AddOptionalData(Counts);
            const auto Wrapped=Code.GetReadView();
            VS=RHICreateVertexShader(FRHICreateShaderDesc(Wrapped));
            if(!VS) return nullptr;
            VS->SetHash(FShaderHash(FXxHash64::HashBuffer(Dx.GetData(),Dx.Num())));
            FVertexDeclarationElementList E;E.Add(FVertexElement(0,0,VET_Float3,0,12));
            Declaration=PipelineStateCache::GetOrCreateVertexDeclaration(E);
            ViewLayout=RHICreateUniformBufferLayout(FRHIUniformBufferLayoutInitializer(TEXT("Fuka.G379.View"),71*16));
            PrimitiveLayout=RHICreateUniformBufferLayout(FRHIUniformBufferLayoutInitializer(TEXT("Fuka.G379.Primitive"),4*16));
        }
        alignas(16) FVector4f ViewCB[71]; FMemory::Memzero(ViewCB,sizeof(ViewCB));
        const FMatrix44f VP(View.ViewMatrices.GetTranslatedWorldToClip());
        FMemory::Memcpy(ViewCB,&VP,64);
        ViewCB[70]=FVector4f(FVector3f(View.ViewMatrices.GetPreViewTranslation()),0);
        alignas(16) const FMatrix44f Primitive(World);
        auto ViewBuffer=RHICreateUniformBuffer(ViewCB,ViewLayout,UniformBuffer_SingleFrame);
        auto PrimitiveBuffer=RHICreateUniformBuffer(&Primitive,PrimitiveLayout,UniformBuffer_SingleFrame);
        auto Desc=FRDGTextureDesc::Create2D(SceneDepth->Desc.Extent,PF_DepthStencil,FClearValueBinding::DepthFar,TexCreate_DepthStencilTargetable|TexCreate_ShaderResource);
        auto Target=Graph.CreateTexture(Desc,TEXT("OriginalFuka.G379.Depth"));
        auto* P=Graph.AllocParameters<FFukaOriginalDepthParameters>();
        P->RenderTargets.DepthStencil=FDepthStencilBinding(Target,ERenderTargetLoadAction::EClear,ERenderTargetLoadAction::EClear,FExclusiveDepthStencil::DepthWrite_StencilWrite);
        // G376/G379/G382 share the G954 position allocation. The eight other PSO1154 sections use a distinct position stream.
        struct FDraw { FBufferRHIRef Positions,Indices;uint32 NumVertices,First,Tris; };
        TArray<FDraw,TInlineAllocator<3>> Draws;
        for(const uint32 I:{9u,11u,10u}) {
            const auto& S=Geometry.Sections[I]; if(!S.PositionBuffer || !S.IndexBuffer || !S.NumPrimitives) return nullptr;
            Draws.Add({S.PositionBuffer->GetBuffer(),S.IndexBuffer->GetBuffer(),S.TotalVertexCount,S.IndexBaseIndex,S.NumPrimitives});
        }
        Graph.AddPass(RDG_EVENT_NAME("OriginalFuka.NativeDepth1154"),P,ERDGPassFlags::Raster,
            [this,Draws,ViewBuffer,PrimitiveBuffer,Rect](FRHICommandList& Cmd){
            FGraphicsPipelineStateInitializer PSO;Cmd.ApplyCachedRenderTargets(PSO);
            PSO.PrimitiveType=PT_TriangleList;PSO.BlendState=TStaticBlendState<>::GetRHI();
            PSO.RasterizerState=TStaticRasterizerState<FM_Solid,CM_CW>::GetRHI();
            PSO.DepthStencilState=TStaticDepthStencilState<true,CF_GreaterEqual>::GetRHI();
            PSO.BoundShaderState.VertexDeclarationRHI=Declaration;
            PSO.BoundShaderState.VertexShaderRHI=VS;
            SetGraphicsPipelineState(Cmd,PSO,0);
            auto& Params=Cmd.GetScratchShaderParameters();
            Params.SetShaderUniformBuffer(0,ViewBuffer);Params.SetShaderUniformBuffer(1,PrimitiveBuffer);
            Cmd.SetBatchedShaderParameters(VS,Params);
            Cmd.SetViewport(Rect.Min.X,Rect.Min.Y,0,Rect.Max.X,Rect.Max.Y,1);
            for(const auto& D:Draws) {
                Cmd.SetStreamSource(0,D.Positions,0);
                Cmd.DrawIndexedPrimitive(D.Indices,0,0,D.NumVertices,D.First,D.Tris,1);
            }
        });
        return Target;
    }
};
