#include "OriginalPXAO.h"

#include "GlobalShader.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "ShaderParameterStruct.h"

BEGIN_GLOBAL_SHADER_PARAMETER_STRUCT(FOriginalPXAOControls, )
    SHADER_PARAMETER_ARRAY(FUintVector4, ControlRegisters, [6])
END_GLOBAL_SHADER_PARAMETER_STRUCT()
IMPLEMENT_GLOBAL_SHADER_PARAMETER_STRUCT(FOriginalPXAOControls, "OriginalPXAOControls");

BEGIN_GLOBAL_SHADER_PARAMETER_STRUCT(FOriginalPXAOView, )
    SHADER_PARAMETER_ARRAY(FVector4f, ViewRegisters, [133])
END_GLOBAL_SHADER_PARAMETER_STRUCT()
IMPLEMENT_GLOBAL_SHADER_PARAMETER_STRUCT(FOriginalPXAOView, "OriginalPXAOView");

class FOriginalPXAOTemporalCS final : public FGlobalShader
{
    DECLARE_GLOBAL_SHADER(FOriginalPXAOTemporalCS);
    SHADER_USE_PARAMETER_STRUCT(FOriginalPXAOTemporalCS, FGlobalShader);
public:
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
        SHADER_PARAMETER_RDG_UNIFORM_BUFFER(FOriginalPXAOControls, OriginalPXAOControls)
        SHADER_PARAMETER_RDG_UNIFORM_BUFFER(FOriginalPXAOView, OriginalPXAOView)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float4>, PXDepth)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float4>, PXEncodedVelocity)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float4>, PXCurrentNormal)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float4>, PXPreviousNormal)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float4>, PXCurrentAO)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float4>, PXHistoryAO)
        SHADER_PARAMETER_SAMPLER(SamplerState, PXCurrentSampler)
        SHADER_PARAMETER_SAMPLER(SamplerState, PXHistorySampler)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, PXFilteredAO)
    END_SHADER_PARAMETER_STRUCT()

    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
    {
        return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
    }
};

IMPLEMENT_GLOBAL_SHADER(FOriginalPXAOTemporalCS,
    "/Plugin/OriginalPXAO/Private/OriginalPXAOTemporal.usf", "TemporalFilterAOCS", SF_Compute);

void OriginalPXAO::AddTemporalFilterPass(FRDGBuilder& GraphBuilder, ERHIFeatureLevel::Type FeatureLevel,
    const FLegacyConstants& Constants, const FTemporalInputs& Inputs)
{
    static_assert(sizeof(FOriginalPXAOControls::ControlRegisters) == sizeof(Constants.AO));
    static_assert(sizeof(FOriginalPXAOView::ViewRegisters) == sizeof(Constants.View));

    auto* Controls = GraphBuilder.AllocParameters<FOriginalPXAOControls>();
    auto* View = GraphBuilder.AllocParameters<FOriginalPXAOView>();
    FMemory::Memcpy(&Controls->ControlRegisters, Constants.AO, sizeof(Constants.AO));
    FMemory::Memcpy(&View->ViewRegisters, Constants.View, sizeof(Constants.View));

    auto* Parameters = GraphBuilder.AllocParameters<FOriginalPXAOTemporalCS::FParameters>();
    Parameters->OriginalPXAOControls = GraphBuilder.CreateUniformBuffer(Controls);
    Parameters->OriginalPXAOView = GraphBuilder.CreateUniformBuffer(View);
    Parameters->PXDepth = Inputs.Depth;
    Parameters->PXEncodedVelocity = Inputs.EncodedVelocity;
    Parameters->PXCurrentNormal = Inputs.CurrentNormal;
    Parameters->PXPreviousNormal = Inputs.PreviousNormal;
    Parameters->PXCurrentAO = Inputs.CurrentAO;
    Parameters->PXHistoryAO = Inputs.HistoryAO;
    Parameters->PXCurrentSampler = Inputs.CurrentSampler;
    Parameters->PXHistorySampler = Inputs.HistorySampler;
    Parameters->PXFilteredAO = GraphBuilder.CreateUAV(FRDGTextureUAVDesc(Inputs.Output));

    TShaderMapRef<FOriginalPXAOTemporalCS> Shader(GetGlobalShaderMap(FeatureLevel));
    FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("OriginalPXAO.TemporalFilter"),
        Shader, Parameters, FComputeShaderUtils::GetGroupCount(Inputs.Output->Desc.Extent, 8));
}
