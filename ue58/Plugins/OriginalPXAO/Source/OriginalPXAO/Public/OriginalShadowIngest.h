#pragma once
#include "CoreMinimal.h"
#include "RenderGraphFwd.h"
#include "RHIFeatureLevel.h"

namespace OriginalPXAO
{
struct alignas(16) FShadowIngestConstants
{
    FUintVector4 Denoiser[27]; // Original b0 registers, preserved verbatim.
    FUintVector4 View[133];    // Original b1 registers read by this permutation.
};

struct FShadowIngestInputs
{
    FRDGTextureRef DeviceDepth;
    FRDGTextureRef ShadowMask[4];  // R = visibility, G = closest-ray distance
    FRDGTextureRef Output[2];     // Two distinct writable RGBA16F textures.
    FIntPoint DispatchGroups;    // Exact legacy 8 x 8 thread-group dispatch.
};

ORIGINALPXAO_API bool AddShadowIngestPass(FRDGBuilder& Graph, ERHIFeatureLevel::Type FeatureLevel,
    const FShadowIngestConstants& Constants, const FShadowIngestInputs& Inputs);
}
