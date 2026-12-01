#pragma once

#include "CoreMinimal.h"
#include "RenderGraphFwd.h"
#include "RHIFwd.h"
#include "RHIFeatureLevel.h"

namespace OriginalPXAO
{
// Slots are 16-byte legacy D3D registers. The filter reads b0.c5.x and nine b1 slots.
struct alignas(16) FLegacyConstants
{
    FUintVector4 AO[6];
    FVector4f View[133];
};
static_assert(STRUCT_OFFSET(FLegacyConstants, View) == 96);
static_assert(sizeof(FLegacyConstants) == 96 + 133 * 16);

struct FTemporalInputs
{
    FRDGTextureRef Depth;
    FRDGTextureRef EncodedVelocity;
    FRDGTextureRef CurrentNormal;
    FRDGTextureRef PreviousNormal;
    FRDGTextureRef CurrentAO;
    FRDGTextureRef HistoryAO;
    FRHISamplerState* CurrentSampler;
    FRHISamplerState* HistorySampler;
    // A distinct, UAV-capable 2D target. Dispatch covers mip zero in full.
    FRDGTextureRef Output;
};

// Call from a render-thread graph. The caller imports history and consumes or extracts Output.
ORIGINALPXAO_API void AddTemporalFilterPass(
    FRDGBuilder& GraphBuilder,
    ERHIFeatureLevel::Type FeatureLevel,
    const FLegacyConstants& Constants,
    const FTemporalInputs& Inputs);
}
