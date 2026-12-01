#pragma once
#include <cstdint>
// Win64 little-endian D3D12 ABI. Portable descriptors contain values, never COM or GPU pointers.
struct FaceSrv { uint32_t resource; D3D12_SHADER_RESOURCE_VIEW_DESC desc; };
struct FaceBufferView { uint32_t resource,offset,bytes,stride; };
struct FaceCB { uint32_t index,resource,offset; };
struct FaceFixture {
    uint32_t version,color,depth,indices,instances,indexStart;
    int32_t baseVertex;
    uint32_t startInstance;
    D3D12_VIEWPORT viewport;
    D3D12_RECT scissor;
    FaceBufferView vertices[2],index;
    FaceCB constants[7];
    FaceSrv pixel[26],vertex[3];
    D3D12_SAMPLER_DESC samplers[11];
    D3D12_BLEND_DESC blend;
    D3D12_RASTERIZER_DESC raster;
    D3D12_DEPTH_STENCIL_DESC1 depthState;
    DXGI_FORMAT colorFormat,depthFormat;
    D3D12_DSV_FLAGS depthViewFlags;
    uint32_t inputCount;
    struct Input { char name[24]; uint32_t index,format,slot,byteOffset,classification,step; } inputs[16];
};
