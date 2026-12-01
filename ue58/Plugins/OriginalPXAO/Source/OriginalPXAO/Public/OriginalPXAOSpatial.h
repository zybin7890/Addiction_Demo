#pragma once
#include "CoreMinimal.h"
#include "RenderGraphFwd.h"
#include "RHIFeatureLevel.h"

namespace OriginalPXAO
{
struct alignas(16) FSpatialViewConstants
{
    FUintVector4 Registers[143]; // Exact bit patterns of the original b0 view registers.
};
struct FSpatialInputs
{
    FRDGTextureRef Depth;
    FRDGTextureRef EncodedNormal;
    FRDGTextureRef NoiseR8UInt;
    FRDGTextureRef TemporalAO;
    FRDGTextureRef OutputAO; // Distinct from TemporalAO; R16_FLOAT with UAV access.
    FIntPoint DispatchExtent; // Original active view. One thread handles two rows.
};
// Returns false when the active RHI cannot run the captured D3D shader.
ORIGINALPXAO_API bool AddSpatialFilterPass(FRDGBuilder& GraphBuilder, ERHIFeatureLevel::Type FeatureLevel,
    const FSpatialViewConstants& View, const FSpatialInputs& Inputs);
}
