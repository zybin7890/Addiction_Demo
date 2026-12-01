#pragma once
#include "Engine/SkeletalMesh.h"
#include "OriginalFukaMesh.generated.h"

UCLASS()
class ORIGINALFUKAMESH_API UOriginalFukaMesh : public USkeletalMesh {
    GENERATED_BODY()
#if WITH_EDITOR
    virtual void BuildLODModel(FSkeletalMeshRenderData& RenderData, const ITargetPlatform* TargetPlatform, int32 LODIndex) override;
    virtual FString BuildDerivedDataKey(const ITargetPlatform* TargetPlatform) override;
#endif
};
