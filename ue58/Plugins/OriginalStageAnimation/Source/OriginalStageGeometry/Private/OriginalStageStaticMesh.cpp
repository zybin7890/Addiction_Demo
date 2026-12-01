#include "OriginalStageStaticMesh.h"
#include "StaticMeshResources.h"
#include "Modules/ModuleManager.h"

IMPLEMENT_MODULE(FDefaultModuleImpl, OriginalStageGeometry)

void UOriginalStageStaticMesh::PreserveSourceUVLayout() {
    auto* Render = GetRenderData();
    if (!Render || OriginalUVChannels <= 0) return;
    if (bHasOriginalBounds) {
        Render->Bounds = OriginalRenderBounds;
        SetExtendedBounds(OriginalExtendedBounds);
    }
#if WITH_EDITOR
    // The standard derived-data builder initializes bounds and acceleration data.
    // Restore the ordered render vertices from the editable authored LOD before RHI upload.
    if (bHasOriginalBounds && !bDoFastBuild && RestoredRenderData != Render &&
        Render->LODResources.Num() == 1 && IsMeshDescriptionValid(0)) {
        auto& LOD = Render->LODResources[0];
        check(!LOD.VertexBuffers.StaticMeshVertexBuffer.IsInitialized());
        LOD.Sections.Reset();
        delete LOD.AdditionalIndexBuffers;
        LOD.AdditionalIndexBuffers = nullptr;
        LOD.bHasWireframeIndices = false;
        BuildFromMeshDescription(*GetMeshDescription(0), LOD);
        Render->ResolveSectionInfo(this);
        RestoredRenderData = Render;
    }
#endif
    for (auto& LOD : Render->LODResources) {
        auto& Vertices = LOD.VertexBuffers.StaticMeshVertexBuffer;
        const uint32 PriorChannels = Vertices.GetNumTexCoords();
        const uint32 SourceChannels = uint32(OriginalUVChannels);
        const uint32 Count = Vertices.GetNumVertices();
        if (Count == 0 || PriorChannels == SourceChannels) continue;
        check(PriorChannels > SourceChannels);
        check(!Vertices.IsInitialized());
        check(!Vertices.GetUseHighPrecisionTangentBasis() && !Vertices.GetUseFullPrecisionUVs());
        const uint8* PriorUVs = static_cast<const uint8*>(Vertices.GetTexCoordData());
        const uint8* PriorTangents = static_cast<const uint8*>(Vertices.GetTangentData());
        check(PriorUVs && PriorTangents);
        TArray<uint8> Tangents;
        Tangents.Append(PriorTangents, Count * 8);
        TArray<uint8> UVs;
        UVs.SetNumUninitialized(Count * SourceChannels * 4);
        for (uint32 Index = 0; Index < Count; ++Index) {
            FMemory::Memcpy(UVs.GetData() + Index * SourceChannels * 4,
                PriorUVs + Index * PriorChannels * 4, SourceChannels * 4);
        }
        Vertices.Init(Count, SourceChannels, true);
        FMemory::Memcpy(Vertices.GetTangentData(), Tangents.GetData(), Tangents.Num());
        FMemory::Memcpy(Vertices.GetTexCoordData(), UVs.GetData(), UVs.Num());
    }
}

void UOriginalStageStaticMesh::InitResources() {
    PreserveSourceUVLayout();
    Super::InitResources();
}

void UOriginalStageStaticMesh::PostLoad() {
    Super::PostLoad();
    // The commandlet and dedicated-server paths skip resource initialization.
    if (!FApp::CanEverRender()) PreserveSourceUVLayout();
}
