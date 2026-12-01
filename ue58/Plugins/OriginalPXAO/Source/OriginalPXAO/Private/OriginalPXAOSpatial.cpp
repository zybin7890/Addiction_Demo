#include "OriginalPXAOSpatial.h"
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

BEGIN_GLOBAL_SHADER_PARAMETER_STRUCT(FOriginalPXAOSpatialView, )
    SHADER_PARAMETER_ARRAY(FUintVector4, Registers, [143])
END_GLOBAL_SHADER_PARAMETER_STRUCT()
IMPLEMENT_GLOBAL_SHADER_PARAMETER_STRUCT(FOriginalPXAOSpatialView, "OriginalPXAOSpatialView");

BEGIN_SHADER_PARAMETER_STRUCT(FOriginalPXAOSpatialParameters, )
    SHADER_PARAMETER_RDG_UNIFORM_BUFFER(FOriginalPXAOSpatialView, View)
    SHADER_PARAMETER_RDG_TEXTURE(Texture2D, Depth)
    SHADER_PARAMETER_RDG_TEXTURE(Texture2D, EncodedNormal)
    SHADER_PARAMETER_RDG_TEXTURE(Texture2D, Noise)
    SHADER_PARAMETER_RDG_TEXTURE(Texture2D, Temporal)
    SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float>, Output)
END_SHADER_PARAMETER_STRUCT()

class FOriginalSpatialShader : public FRenderResource
{
public:
    FComputeShaderRHIRef Shader;
    void InitRHI(FRHICommandListBase&) override
    {
        if (RHIGetInterfaceType()!=ERHIInterfaceType::D3D12 && RHIGetInterfaceType()!=ERHIInterfaceType::D3D11) return;
        const FString File=IPluginManager::Get().FindPlugin(TEXT("OriginalPXAO"))->GetBaseDir()
            / TEXT("Shaders/Bytecode/OriginalSpatialFilter.dxbc");
        TArray<uint8> Original;
        if(!FFileHelper::LoadFileToArray(Original,*File))
        {
            UE_LOG(LogTemp,Error,TEXT("Could not read the original PX spatial AO shader %s"),*File);
            return;
        }
        // UE's D3D RHI expects its resource table before the bytecode and binding-count metadata after it.
        FShaderCode Code;
        FShaderResourceTable Table;
        FMemoryWriter Writer(Code.GetWriteAccess());
        Writer << Table;
        Writer.Serialize(Original.GetData(),Original.Num());
        FShaderCodePackedResourceCounts Counts{};
        Counts.NumSamplers=1; Counts.NumSRVs=4; Counts.NumCBs=1; Counts.NumUAVs=1;
        Code.AddOptionalData(Counts);
        Shader = RHICreateComputeShader(FRHICreateShaderDesc(Code.GetReadView()));
        if (Shader)
        {
            Shader->SetHash(FShaderHash(FXxHash64::HashBuffer(Original.GetData(), Original.Num())));
        }
    }
    void ReleaseRHI() override { Shader.SafeRelease(); }
};
static TGlobalResource<FOriginalSpatialShader> GOriginalSpatialShader;

bool OriginalPXAO::AddSpatialFilterPass(FRDGBuilder& Graph, ERHIFeatureLevel::Type FeatureLevel,
    const FSpatialViewConstants& View, const FSpatialInputs& Inputs)
{
    if (!GOriginalSpatialShader.Shader.IsValid() || FeatureLevel < ERHIFeatureLevel::SM5)
    {
        return false;
    }
    check(Inputs.OutputAO!=Inputs.TemporalAO);
    check(Inputs.OutputAO->Desc.Format==PF_R16F && Inputs.NoiseR8UInt->Desc.Format==PF_R8_UINT);
    auto* LegacyView=Graph.AllocParameters<FOriginalPXAOSpatialView>();
    static_assert(sizeof(LegacyView->Registers)==sizeof(View.Registers));
    FMemory::Memcpy(&LegacyView->Registers,View.Registers,sizeof(View.Registers));
    auto* Pass=Graph.AllocParameters<FOriginalPXAOSpatialParameters>();
    Pass->View=Graph.CreateUniformBuffer(LegacyView);
    Pass->Depth=Inputs.Depth;
    Pass->EncodedNormal=Inputs.EncodedNormal;
    Pass->Noise=Inputs.NoiseR8UInt;
    Pass->Temporal=Inputs.TemporalAO;
    Pass->Output=Graph.CreateUAV(FRDGTextureUAVDesc(Inputs.OutputAO));
    const FIntVector Groups(FMath::DivideAndRoundUp(Inputs.DispatchExtent.X,8),
        FMath::DivideAndRoundUp(Inputs.DispatchExtent.Y,16),1);
    Graph.AddPass(RDG_EVENT_NAME("OriginalPXAO.SpatialFilter"),Pass,ERDGPassFlags::Compute,
        [Pass,Groups](FRHIComputeCommandList& Cmd)
        {
            FRHIComputeShader* Shader=GOriginalSpatialShader.Shader.GetReference();
            SetComputePipelineState(Cmd,Shader);
            auto& Params=Cmd.GetScratchShaderParameters();
            Params.SetShaderUniformBuffer(0,Pass->View->GetRHI());
            Params.SetShaderTexture(0,Pass->Depth->GetRHI());
            Params.SetShaderTexture(1,Pass->EncodedNormal->GetRHI());
            Params.SetShaderTexture(2,Pass->Noise->GetRHI());
            Params.SetShaderTexture(3,Pass->Temporal->GetRHI());
            Params.SetShaderSampler(0,TStaticSamplerState<SF_Point,AM_Clamp,AM_Clamp,AM_Clamp>::GetRHI());
            Params.SetUAVParameter(0,Pass->Output->GetRHI());
            Cmd.SetBatchedShaderParameters(Shader,Params);
            Cmd.DispatchComputeShader(Groups.X,Groups.Y,Groups.Z);
        });
    return true;
}
