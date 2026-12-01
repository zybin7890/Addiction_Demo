#include "OriginalFukaMesh.h"
#include "Modules/ModuleManager.h"
IMPLEMENT_MODULE(FDefaultModuleImpl,OriginalFukaMesh)
#if WITH_EDITOR
#include "Animation/MorphTarget.h"
#include "Rendering/SkeletalMeshModel.h"
#include "Rendering/SkeletalMeshLODModel.h"
#include "SkeletalMeshAttributes.h"

FString UOriginalFukaMesh::BuildDerivedDataKey(const ITargetPlatform* Platform) {
    return Super::BuildDerivedDataKey(Platform)+TEXT("_RecoveredVertexStreams_v1");
}
void UOriginalFukaMesh::BuildLODModel(FSkeletalMeshRenderData& Render,const ITargetPlatform* Platform,int32 LODIndex) {
    Super::BuildLODModel(Render,Platform,LODIndex);
    const FMeshDescription* Desc=GetMeshDescription(LODIndex);
    if(!Desc || LODIndex!=0)return;
    auto& Model=GetImportedModel()->LODModels[LODIndex];
    if(Model.NumVertices!=uint32(Desc->Vertices().Num()) || Desc->VertexInstances().Num()!=Desc->Vertices().Num() || Desc->Triangles().Num()*3!=Model.IndexBuffer.Num())return;
    FSkeletalMeshConstAttributes A(*Desc);
    auto TX=A.GetVertexInstanceTangents();auto NZ=A.GetVertexInstanceNormals();auto Sign=A.GetVertexInstanceBinormalSigns();
    const TArray<int32> Mapping=Model.MeshToImportVertexMap;
    TBitArray<> Seen(false,Model.NumVertices);
    for(auto& Sec:Model.Sections) {
        for(int J=0;J<Sec.NumVertices;J++){
            int Old=Sec.BaseVertexIndex+J;int New=Mapping[Old];
            if(New<int(Sec.BaseVertexIndex)||New>=int(Sec.BaseVertexIndex)+Sec.NumVertices || Seen[New])return;
            Seen[New]=true;
        }
    }
    for(auto& Sec:Model.Sections) {
        TArray<FSoftSkinVertex> Sorted;Sorted.SetNum(Sec.NumVertices);
        auto LocalNew=[&](int Old){return Mapping[Sec.BaseVertexIndex+Old]-int(Sec.BaseVertexIndex);};
        TMap<int32,TArray<int32>> Overlaps;
        for(auto& P:Sec.OverlappingVertices){auto& Pairs=Overlaps.Add(LocalNew(P.Key));for(auto J:P.Value)Pairs.Add(LocalNew(J));}
        Sec.OverlappingVertices=MoveTemp(Overlaps);
        for(int J=0;J<Sec.NumVertices;J++){
            int New=Mapping[Sec.BaseVertexIndex+J];FVertexInstanceID VI(New);auto& Out=Sorted[LocalNew(J)];Out=Sec.SoftVertices[J];
            FVector3f X=TX[VI],Z=NZ[VI],Y=FVector3f::CrossProduct(Z,X);
            // A packed zero/collinear basis can still carry a determinant sign. Sub-quantum components keep the identical GPU bytes.
            if(Y.SizeSquared()<1.e-15f){
                if(Z.SizeSquared()<1.e-15f)Z=FVector3f(0,0,0.001f);
                FVector3f Axis=FMath::Abs(Z.X)<FMath::Abs(Z.Y)?FVector3f(1,0,0):FVector3f(0,1,0);
                if(FVector3f::CrossProduct(Z,Axis).SizeSquared()<1.e-16f)Axis=FVector3f(0,0,1);
                X+=FVector3f::CrossProduct(Z,Axis).GetSafeNormal(1.e-20f)*0.001f;
                Y=FVector3f::CrossProduct(Z,X);
            }
            Out.TangentX=X;Out.TangentZ=FVector4f(Z,Sign[VI]);Out.TangentY=Y.GetSafeNormal(1.e-20f)*Sign[VI];
        }
        Sec.SoftVertices=MoveTemp(Sorted);
    }
    for(int I=0;I<Model.MeshToImportVertexMap.Num();I++) Model.MeshToImportVertexMap[I]=I;
    auto& Raw=Model.GetRawPointIndices(); if(Raw.Num()==Mapping.Num()){auto OldRaw=Raw;for(int I=0;I<Mapping.Num();I++)Raw[Mapping[I]]=OldRaw[I];}
    for(const FTriangleID T:Desc->Triangles().GetElementIDs()){
        const auto Corners=Desc->GetTriangleVertexInstances(T);
        for(int K=0;K<3;K++)Model.IndexBuffer[T.GetValue()*3+K]=Desc->GetVertexInstanceVertex(Corners[K]).GetValue();
    }
    for(auto& Morph:GetMorphTargets()) {
        if(!Morph || !Morph->GetMorphLODModels().IsValidIndex(LODIndex))continue;
        auto& D=Morph->GetMorphLODModels()[LODIndex].Vertices;
        for(auto& V:D)V.SourceIdx=Mapping[V.SourceIdx];
        D.Sort([](const FMorphTargetDelta& X,const FMorphTargetDelta& Y){return X.SourceIdx<Y.SourceIdx;});
    }
}
#endif

