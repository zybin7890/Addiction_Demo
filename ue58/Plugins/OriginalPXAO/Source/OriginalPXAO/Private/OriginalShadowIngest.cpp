#include "OriginalShadowIngest.h"
#include "DynamicRHI.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/FileHelper.h"
#include "PipelineStateCache.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "RHIStaticStates.h"
#include "Serialization/MemoryWriter.h"
#include "ShaderCore.h"
#include "ShaderParameterStruct.h"

BEGIN_GLOBAL_SHADER_PARAMETER_STRUCT(FOriginalShadowDenoiserCB, )
    SHADER_PARAMETER_ARRAY(FUintVector4, Registers, [27])
END_GLOBAL_SHADER_PARAMETER_STRUCT()
IMPLEMENT_GLOBAL_SHADER_PARAMETER_STRUCT(FOriginalShadowDenoiserCB, "OriginalShadowDenoiserCB");

BEGIN_GLOBAL_SHADER_PARAMETER_STRUCT(FOriginalShadowViewCB, )
    SHADER_PARAMETER_ARRAY(FUintVector4, Registers, [133])
END_GLOBAL_SHADER_PARAMETER_STRUCT()
IMPLEMENT_GLOBAL_SHADER_PARAMETER_STRUCT(FOriginalShadowViewCB, "OriginalShadowViewCB");

BEGIN_SHADER_PARAMETER_STRUCT(FShadowIngestPassParameters, )
    SHADER_PARAMETER_RDG_UNIFORM_BUFFER(FOriginalShadowDenoiserCB, Denoiser)
    SHADER_PARAMETER_RDG_UNIFORM_BUFFER(FOriginalShadowViewCB, View)
    SHADER_PARAMETER_RDG_TEXTURE(Texture2D, Depth)
    SHADER_PARAMETER_RDG_TEXTURE_ARRAY(Texture2D, ShadowMask, [4])
    SHADER_PARAMETER_RDG_TEXTURE_UAV_ARRAY(RWTexture2D<float4>, Output, [2])
END_SHADER_PARAMETER_STRUCT()

class FCapturedShadowIngestShader : public FRenderResource
{
public:
    FComputeShaderRHIRef Shader;
    void InitRHI(FRHICommandListBase&) override
    {
        if (RHIGetInterfaceType()!=ERHIInterfaceType::D3D12 && RHIGetInterfaceType()!=ERHIInterfaceType::D3D11) return;
        const FString Path=IPluginManager::Get().FindPlugin(TEXT("OriginalPXAO"))->GetBaseDir()
            / TEXT("Shaders/Bytecode/OriginalShadowIngest.dxbc");
        TArray<uint8> Original;
        if (!FFileHelper::LoadFileToArray(Original,*Path))
        {
            UE_LOG(LogTemp,Error,TEXT("Could not read original shadow ingest bytecode %s"),*Path);
            return;
        }
        FShaderCode Code;
        FShaderResourceTable Table;
        FMemoryWriter Writer(Code.GetWriteAccess());
        Writer << Table;
        Writer.Serialize(Original.GetData(), Original.Num());
        FShaderCodePackedResourceCounts Counts{};
        Counts.NumSamplers=1; Counts.NumSRVs=5; Counts.NumCBs=2; Counts.NumUAVs=2;
        Code.AddOptionalData(Counts);
        Shader=RHICreateComputeShader(FRHICreateShaderDesc(Code.GetReadView()));
        if (Shader) Shader->SetHash(FShaderHash(FXxHash64::HashBuffer(Original.GetData(),Original.Num())));
    }
    void ReleaseRHI() override { Shader.SafeRelease(); }
};
static TGlobalResource<FCapturedShadowIngestShader> GIngest;

bool OriginalPXAO::AddShadowIngestPass(FRDGBuilder& Graph, ERHIFeatureLevel::Type FeatureLevel,
    const FShadowIngestConstants& Constants, const FShadowIngestInputs& Inputs)
{
    if (!GIngest.Shader.IsValid() || FeatureLevel < ERHIFeatureLevel::SM5) return false;
    check(Inputs.Output[0]!=Inputs.Output[1]);
    auto* Denoiser=Graph.AllocParameters<FOriginalShadowDenoiserCB>();
    auto* View=Graph.AllocParameters<FOriginalShadowViewCB>();
    FMemory::Memcpy(&Denoiser->Registers,Constants.Denoiser,sizeof(Constants.Denoiser));
    FMemory::Memcpy(&View->Registers,Constants.View,sizeof(Constants.View));
    auto* Pass=Graph.AllocParameters<FShadowIngestPassParameters>();
    Pass->Denoiser=Graph.CreateUniformBuffer(Denoiser);
    Pass->View=Graph.CreateUniformBuffer(View);
    Pass->Depth=Inputs.DeviceDepth;
    for(int32 I=0; I<4; ++I) Pass->ShadowMask[I]=Inputs.ShadowMask[I];
    for(int32 I=0; I<2; ++I) Pass->Output[I]=Graph.CreateUAV(FRDGTextureUAVDesc(Inputs.Output[I]));
    Graph.AddPass(RDG_EVENT_NAME("OriginalPXAO.ShadowIngest"),Pass,ERDGPassFlags::Compute,
        [Pass, Groups=Inputs.DispatchGroups](FRHIComputeCommandList& Cmd)
        {
            FRHIComputeShader* Shader=GIngest.Shader.GetReference();
            SetComputePipelineState(Cmd,Shader);
            auto& Params=Cmd.GetScratchShaderParameters();
            Params.SetShaderUniformBuffer(0,Pass->Denoiser->GetRHI());
            Params.SetShaderUniformBuffer(1,Pass->View->GetRHI());
            Params.SetShaderTexture(0,Pass->Depth->GetRHI());
            for(int32 I=0; I<4; ++I) Params.SetShaderTexture(I+1,Pass->ShadowMask[I]->GetRHI());
            Params.SetShaderSampler(0,TStaticSamplerState<SF_Point,AM_Clamp,AM_Clamp,AM_Clamp>::GetRHI());
            for(int32 I=0; I<2; ++I) Params.SetUAVParameter(I,Pass->Output[I]->GetRHI());
            Cmd.SetBatchedShaderParameters(Shader,Params);
            Cmd.DispatchComputeShader(Groups.X, Groups.Y, 1);
        });
    return true;
}
