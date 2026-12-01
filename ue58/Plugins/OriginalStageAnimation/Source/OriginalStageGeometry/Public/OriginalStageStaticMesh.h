#pragma once
#include "Engine/StaticMesh.h"
#include "OriginalStageStaticMesh.generated.h"

UCLASS()
class ORIGINALSTAGEGEOMETRY_API UOriginalStageStaticMesh : public UStaticMesh {
    GENERATED_BODY()
public:
    UPROPERTY()
    int32 OriginalUVChannels = 0;
    UPROPERTY()
    FBoxSphereBounds OriginalRenderBounds = FBoxSphereBounds(ForceInit);
    UPROPERTY()
    FBoxSphereBounds OriginalExtendedBounds = FBoxSphereBounds(ForceInit);
    UPROPERTY()
    bool bHasOriginalBounds = false;
    virtual void InitResources() override;
    virtual void PostLoad() override;
private:
    FStaticMeshRenderData* RestoredRenderData = nullptr;
    void PreserveSourceUVLayout();
};
