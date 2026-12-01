#include "OriginalFaceCheckCommandlet.h"
#include "Modules/ModuleManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "RenderingThread.h"
#include "ID3D12DynamicRHI.h"
#include "FaceFixture.h"
#include <stdexcept>
#include <string>
#include <vector>
#include <map>
#include <set>
#include <cstring>

IMPLEMENT_MODULE(FDefaultModuleImpl, OriginalFaceReplay);

namespace OriginalFace {
template <typename T> using Ref=TRefCountPtr<T>;
static void Require(bool Pass, const char* Message) {
    if (!Pass) throw std::runtime_error(Message);
}
static void Checked(HRESULT Result, const char* Name) {
    if (FAILED(Result)) throw std::runtime_error(std::string(Name)+" HRESULT "+std::to_string((unsigned)Result));
}
static TArray<uint8> Bytes(const FString& File) {
    TArray<uint8> Value;
    if (!FFileHelper::LoadFileToArray(Value,*File)) throw std::runtime_error(TCHAR_TO_UTF8(*File));
    return Value;
}
template <typename T> static T ReadStruct(const FString& File) {
    TArray<uint8> Raw=Bytes(File);
    Require(Raw.Num()==sizeof(T),"Unexpected Win64 descriptor layout");
    T Value; FMemory::Memcpy(&Value,Raw.GetData(),sizeof(Value)); return Value;
}
static D3D12_RESOURCE_DESC BufferDesc(uint64 Size) {
    D3D12_RESOURCE_DESC D{};D.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;D.Width=Size;
    D.Height=1;D.DepthOrArraySize=1;D.MipLevels=1;D.SampleDesc.Count=1;D.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;return D;
}
static Ref<ID3D12Resource> MakeResource(ID3D12Device* Device,D3D12_HEAP_TYPE Type,const D3D12_RESOURCE_DESC& Desc,D3D12_RESOURCE_STATES Initial) {
    D3D12_HEAP_PROPERTIES Heap{};Heap.Type=Type;Heap.CreationNodeMask=1;Heap.VisibleNodeMask=1;
    Ref<ID3D12Resource> Resource;
    Checked(Device->CreateCommittedResource(&Heap,D3D12_HEAP_FLAG_NONE,&Desc,Initial,nullptr,IID_PPV_ARGS(Resource.GetInitReference())),"CreateCommittedResource");
    return Resource;
}
static void Change(ID3D12GraphicsCommandList* List, ID3D12Resource* Resource,D3D12_RESOURCE_STATES From,D3D12_RESOURCE_STATES To,UINT Sub=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES) {
    D3D12_RESOURCE_BARRIER B{}; B.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    B.Transition.pResource=Resource;B.Transition.StateBefore=From;B.Transition.StateAfter=To;B.Transition.Subresource=Sub;List->ResourceBarrier(1,&B);
}
static Ref<ID3D12DescriptorHeap> MakeHeap(ID3D12Device* Device,D3D12_DESCRIPTOR_HEAP_TYPE Type,UINT Count,bool Visible) {
    D3D12_DESCRIPTOR_HEAP_DESC D{};D.Type=Type;D.NumDescriptors=Count;D.Flags=Visible?D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE:D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    Ref<ID3D12DescriptorHeap> H;Checked(Device->CreateDescriptorHeap(&D,IID_PPV_ARGS(H.GetInitReference())),"CreateDescriptorHeap"); return H;
}
struct Submission {
    ID3D12Device* Device;ID3D12CommandQueue* Queue;FString Folder;
    Ref<ID3D12CommandAllocator> Alloc;Ref<ID3D12GraphicsCommandList> List;
    std::map<unsigned,Ref<ID3D12Resource>> Resources;
    std::vector<Ref<ID3D12Resource>> Uploads;

    void Upload(unsigned Id,const FaceFixture& F) {
        FString Prefix=Folder/FString::Printf(TEXT("face-%u"),Id);
        auto D=ReadStruct<D3D12_RESOURCE_DESC>(Prefix+TEXT(".desc"));
        auto Raw=Bytes(Prefix+TEXT(".bin"));
        const bool Buffer=D.Dimension==D3D12_RESOURCE_DIMENSION_BUFFER;
        UINT Subs=1;
        if (!Buffer) {
            D3D12_FEATURE_DATA_FORMAT_INFO Info{D.Format};
            Checked(Device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_INFO,&Info,sizeof(Info)),"format");
            Subs=D.MipLevels*Info.PlaneCount*(D.Dimension==D3D12_RESOURCE_DIMENSION_TEXTURE3D?1:D.DepthOrArraySize);
        }
        std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> Footprints(Subs);
        UINT64 Size=D.Width;
        if (!Buffer) Device->GetCopyableFootprints(&D,0,Subs,0,Footprints.data(),nullptr,nullptr,&Size);
        Require(Size==(uint64)Raw.Num(),"Incorrect captured resource size");
        D.Alignment=0;
        auto Target=MakeResource(Device,D3D12_HEAP_TYPE_DEFAULT,D,D3D12_RESOURCE_STATE_COPY_DEST);
        auto Staging=MakeResource(Device,D3D12_HEAP_TYPE_UPLOAD,BufferDesc(Size),D3D12_RESOURCE_STATE_GENERIC_READ);
        void* Ptr=nullptr;D3D12_RANGE Empty{0,0};
        Checked(Staging->Map(0,&Empty,&Ptr),"Map upload");FMemory::Memcpy(Ptr,Raw.GetData(),Size);Staging->Unmap(0,nullptr);
        if (Buffer) List->CopyBufferRegion(Target,0,Staging,0,Size);
        else for (UINT I=0;I<Subs;I++) {
            D3D12_TEXTURE_COPY_LOCATION A{};A.pResource=Staging;A.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;A.PlacedFootprint=Footprints[I];
            D3D12_TEXTURE_COPY_LOCATION B{};B.pResource=Target;B.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;B.SubresourceIndex=I;
            List->CopyTextureRegion(&B,0,0,0,&A,nullptr);
        }
        if(Id==F.depth) {
            Require(Subs==2,"Unexpected depth plane count");
            Change(List,Target,D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_DEPTH_READ|D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE|D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,0);
            Change(List,Target,D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_DEPTH_WRITE,1);
        } else {
            Change(List,Target,D3D12_RESOURCE_STATE_COPY_DEST,Id==F.color?D3D12_RESOURCE_STATE_RENDER_TARGET:D3D12_RESOURCE_STATE_GENERIC_READ);
        }
        Resources[Id]=Target;Uploads.push_back(Staging);
    }
    void Run() {
        auto F=ReadStruct<FaceFixture>(Folder/TEXT("bindings.bin"));Require(F.version==1 && F.inputCount<=16 && F.indices>0,"Unsupported face fixture");
        Checked(Device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(Alloc.GetInitReference())),"allocator");
        Checked(Device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,Alloc,nullptr,IID_PPV_ARGS(List.GetInitReference())),"list");
        std::set<unsigned> Ids{F.color,F.depth,F.index.resource};
        for(auto B:F.vertices)Ids.insert(B.resource);
        for(auto B:F.constants)Ids.insert(B.resource);
        for(auto B:F.pixel)Ids.insert(B.resource);
        for(auto B:F.vertex)Ids.insert(B.resource);
        for(auto Id:Ids)Upload(Id,F);
        auto R=Bytes(Folder/TEXT("root.bin")),V=Bytes(Folder/TEXT("VS.dxbc")),P=Bytes(Folder/TEXT("PS.dxbc"));
        Ref<ID3D12RootSignature> Root;
        Checked(Device->CreateRootSignature(1,R.GetData(),R.Num(),IID_PPV_ARGS(Root.GetInitReference())),"CreateRootSignature");
        D3D12_INPUT_ELEMENT_DESC Elements[16]{};
        for(unsigned I=0;I<F.inputCount;I++){
            auto& E=F.inputs[I];Elements[I]={E.name,E.index,(DXGI_FORMAT)E.format,E.slot,E.byteOffset,(D3D12_INPUT_CLASSIFICATION)E.classification,E.step};
        }
        Require(!F.depthState.DepthBoundsTestEnable,"Unexpected depth bounds test");
        D3D12_GRAPHICS_PIPELINE_STATE_DESC PSO{};
        PSO.pRootSignature=Root;PSO.VS={V.GetData(),(size_t)V.Num()};PSO.PS={P.GetData(),(size_t)P.Num()};PSO.BlendState=F.blend;
        PSO.RasterizerState=F.raster;PSO.DepthStencilState={F.depthState.DepthEnable,F.depthState.DepthWriteMask,F.depthState.DepthFunc,F.depthState.StencilEnable,
            F.depthState.StencilReadMask,F.depthState.StencilWriteMask,F.depthState.FrontFace,F.depthState.BackFace};
        PSO.InputLayout={Elements,F.inputCount};PSO.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        PSO.SampleMask=0xffffffff;PSO.NumRenderTargets=1;PSO.RTVFormats[0]=F.colorFormat;PSO.DSVFormat=F.depthFormat;PSO.SampleDesc.Count=1;PSO.NodeMask=1;
        Ref<ID3D12PipelineState> Pipeline;
        Checked(Device->CreateGraphicsPipelineState(&PSO,IID_PPV_ARGS(Pipeline.GetInitReference())),"CreateGraphicsPipelineState");
        auto Srv=MakeHeap(Device,D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,64,true),Sampler=MakeHeap(Device,D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER,16,true);
        auto Col=MakeHeap(Device,D3D12_DESCRIPTOR_HEAP_TYPE_RTV,1,false),Depth=MakeHeap(Device,D3D12_DESCRIPTOR_HEAP_TYPE_DSV,1,false);
        auto cpu=[&](ID3D12DescriptorHeap* Heap,UINT Index){auto H=Heap->GetCPUDescriptorHandleForHeapStart();H.ptr+=Index*Device->GetDescriptorHandleIncrementSize(Heap->GetDesc().Type);return H;};
        auto gpu=[&](ID3D12DescriptorHeap* Heap,UINT Index){auto H=Heap->GetGPUDescriptorHandleForHeapStart();H.ptr+=Index*Device->GetDescriptorHandleIncrementSize(Heap->GetDesc().Type);return H;};
        for(unsigned I=0;I<26;I++)Device->CreateShaderResourceView(Resources.at(F.pixel[I].resource),&F.pixel[I].desc,cpu(Srv,I));
        for(unsigned I=0;I<3;I++)Device->CreateShaderResourceView(Resources.at(F.vertex[I].resource),&F.vertex[I].desc,cpu(Srv,I+32));
        for(unsigned I=0;I<11;I++)Device->CreateSampler(&F.samplers[I],cpu(Sampler,I));
        D3D12_RENDER_TARGET_VIEW_DESC RTV{};RTV.Format=F.colorFormat;RTV.ViewDimension=D3D12_RTV_DIMENSION_TEXTURE2D;
        D3D12_DEPTH_STENCIL_VIEW_DESC DSV{};DSV.Format=F.depthFormat;DSV.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2D;DSV.Flags=F.depthViewFlags;
        auto RTHandle=cpu(Col,0),DSHandle=cpu(Depth,0);
        auto Color=Resources.at(F.color);Device->CreateRenderTargetView(Color,&RTV,RTHandle);
        Device->CreateDepthStencilView(Resources.at(F.depth),&DSV,DSHandle);
        List->SetPipelineState(Pipeline);List->SetGraphicsRootSignature(Root);
        ID3D12DescriptorHeap* Heaps[]={Srv,Sampler};List->SetDescriptorHeaps(2,Heaps);
        List->SetGraphicsRootDescriptorTable(0,gpu(Srv,0));List->SetGraphicsRootDescriptorTable(1,gpu(Sampler,0));List->SetGraphicsRootDescriptorTable(3,gpu(Srv,32));
        for(auto B:F.constants)List->SetGraphicsRootConstantBufferView(B.index,Resources.at(B.resource)->GetGPUVirtualAddress()+B.offset);
        D3D12_VERTEX_BUFFER_VIEW VB[2];
        for(unsigned I=0;I<2;I++){auto B=F.vertices[I];VB[I]={Resources.at(B.resource)->GetGPUVirtualAddress()+B.offset,B.bytes,B.stride};}
        D3D12_INDEX_BUFFER_VIEW IB{Resources.at(F.index.resource)->GetGPUVirtualAddress()+F.index.offset,F.index.bytes,static_cast<DXGI_FORMAT>(F.index.stride)};
        List->IASetVertexBuffers(0,2,VB);List->IASetIndexBuffer(&IB);List->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        List->RSSetViewports(1,&F.viewport);List->RSSetScissorRects(1,&F.scissor);List->OMSetRenderTargets(1,&RTHandle,false,&DSHandle);
        List->DrawIndexedInstanced(F.indices,F.instances,F.indexStart,F.baseVertex,F.startInstance);
        Change(List,Color,D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_COPY_SOURCE);
        auto Desc=Color->GetDesc();D3D12_PLACED_SUBRESOURCE_FOOTPRINT Footprint;UINT64 Size;
        Device->GetCopyableFootprints(&Desc,0,1,0,&Footprint,nullptr,nullptr,&Size);
        auto Readback=MakeResource(Device,D3D12_HEAP_TYPE_READBACK,BufferDesc(Size),D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION Dest{};Dest.pResource=Readback;Dest.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;Dest.PlacedFootprint=Footprint;
        D3D12_TEXTURE_COPY_LOCATION Source{};Source.pResource=Color;Source.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        List->CopyTextureRegion(&Dest,0,0,0,&Source,nullptr);Checked(List->Close(),"Close");
        ID3D12CommandList* Lists[]={List};Queue->ExecuteCommandLists(1,Lists);
        Ref<ID3D12Fence> Fence;Checked(Device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(Fence.GetInitReference())),"Fence");
        Checked(Queue->Signal(Fence,1),"Signal");Checked(Fence->SetEventOnCompletion(1,nullptr),"Wait for GPU");Checked(Device->GetDeviceRemovedReason(),"Device");
        void* Data=nullptr;D3D12_RANGE Range{0,SIZE_T(Size)};Checked(Readback->Map(0,&Range,&Data),"Map readback");
        const bool Saved=FFileHelper::SaveArrayToFile(MakeArrayView(static_cast<uint8*>(Data),int32(Size)),*(Folder/TEXT("ue58-face-output.bin")));
        UINT64 Diffs=0;auto RefFile=Bytes(Folder/TEXT("reference.bin"));Require(RefFile.Num()==Size,"Reference size");
        for(UINT Y=0;Y<(UINT)F.viewport.Height;Y++)for(UINT X=0;X<(UINT)F.viewport.Width;X++){
            size_t At=Y*Footprint.Footprint.RowPitch+X*8;Diffs+=FMemory::Memcmp((uint8*)Data+At,RefFile.GetData()+At,8)!=0;
        }
        Readback->Unmap(0,nullptr);Require(Saved,"Failed to save native face readback");
        UE_LOG(LogTemp,Display,TEXT("Original face: %llu viewport RGBA16F texels differ, %u indexed vertices, UE native device %p queue %p"),Diffs,F.indices,Device,Queue);
        Require(Diffs==0,"Viewport differs from captured original draw");
    }
};
}
int32 UOriginalFaceCheckCommandlet::Main(const FString& Params)
{
    FString Folder;
    if(!FParse::Value(*Params,TEXT("Fixture="),Folder) || !IsRHID3D12())return 2;
    bool Ok=false;
    ENQUEUE_RENDER_COMMAND(ReplayOriginalFace)([&](FRHICommandListImmediate& Cmd){
        Cmd.ImmediateFlush(EImmediateFlushType::FlushRHIThread);
        try{
            auto* D3D12=GetID3D12DynamicRHI();
            OriginalFace::Submission Stage{D3D12->RHIGetDevice(0),D3D12->RHIGetCommandQueue(),Folder};
            Stage.Run(); Ok=true;
        }catch(const std::exception& Error){UE_LOG(LogTemp,Error,TEXT("Original face GPU replay: %s"),UTF8_TO_TCHAR(Error.what()));}
    });
    FlushRenderingCommands();return Ok?0:1;
}
