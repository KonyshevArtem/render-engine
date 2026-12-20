#ifndef RAYTRACING_COMMON_H
#define RAYTRACING_COMMON_H

#include "../common/global_defines.h"

// Instance mask bit set only on instances that cast shadows. Keep in sync with GraphicsBackendDX12::CreateTLAS
#define RT_INSTANCE_MASK_SHADOW_CASTER 0x80

struct PerInstanceData
{
    uint VerticesBufferIndex;
    uint IndicesBufferIndex;
    uint VertexStride;
    uint UVOffset;
    uint RTMaterialIndex; // Index into RTMaterials
    uint Padding0;
    uint Padding1;
    uint Padding2;
};

struct RTMaterialData
{
    uint AlbedoTextureId; // Index into BindlessTextures; a white texture if the material has no albedo
    uint Padding0;
    uint Padding1;
    uint Padding2;
};

RaytracingAccelerationStructure RTScene : register(RT_SCENE);
StructuredBuffer<PerInstanceData> PerInstanceDataBuffer : register(RT_PER_INSTANCE_DATA);
StructuredBuffer<RTMaterialData> RTMaterials : register(RT_MATERIALS);

ByteAddressBuffer VertexAndIndexBuffers[] : register(BINDLESS_BUFFERS);
Texture2D BindlessTextures[] : register(BINDLESS_TEXTURES);
SamplerState RTBilinearSampler : register(RT_BILINEAR_SAMPLER);

float3 GetHitWorldNormal(uint instanceIndex, uint primitiveIndex, float3x4 worldToObjectMatrix)
{
    PerInstanceData instanceData = PerInstanceDataBuffer[instanceIndex];
    ByteAddressBuffer vertexBuffer = VertexAndIndexBuffers[NonUniformResourceIndex(instanceData.VerticesBufferIndex)];
    ByteAddressBuffer indexBuffer = VertexAndIndexBuffers[NonUniformResourceIndex(instanceData.IndicesBufferIndex)];

    uint3 indices = indexBuffer.Load3(primitiveIndex * 3 * 4);
    float3 p1 = asfloat(vertexBuffer.Load3(instanceData.VertexStride * indices.x));
    float3 p2 = asfloat(vertexBuffer.Load3(instanceData.VertexStride * indices.y));
    float3 p3 = asfloat(vertexBuffer.Load3(instanceData.VertexStride * indices.z));

    float3 objectNormal = normalize(cross(p2 - p1, p3 - p1));
    return normalize(mul(objectNormal, (float3x3)worldToObjectMatrix));
}

// Position is always at offset 0, so UVOffset == 0 means the mesh has no UVs
bool HasUV(uint instanceIndex)
{
    return PerInstanceDataBuffer[instanceIndex].UVOffset != 0;
}

float2 GetHitUV(uint instanceIndex, uint primitiveIndex, float2 barycentrics)
{
    PerInstanceData instanceData = PerInstanceDataBuffer[instanceIndex];
    ByteAddressBuffer vertexBuffer = VertexAndIndexBuffers[NonUniformResourceIndex(instanceData.VerticesBufferIndex)];
    ByteAddressBuffer indexBuffer = VertexAndIndexBuffers[NonUniformResourceIndex(instanceData.IndicesBufferIndex)];

    uint3 indices = indexBuffer.Load3(primitiveIndex * 3 * 4);
    float2 uv1 = asfloat(vertexBuffer.Load2(instanceData.VertexStride * indices.x + instanceData.UVOffset));
    float2 uv2 = asfloat(vertexBuffer.Load2(instanceData.VertexStride * indices.y + instanceData.UVOffset));
    float2 uv3 = asfloat(vertexBuffer.Load2(instanceData.VertexStride * indices.z + instanceData.UVOffset));

    return uv1 * (1 - barycentrics.x - barycentrics.y) + uv2 * barycentrics.x + uv3 * barycentrics.y;
}

// Samples the instance's albedo texture at the given mip level; white for meshes without UVs
float3 GetHitAlbedo(uint instanceIndex, uint primitiveIndex, float2 barycentrics, float mipLevel)
{
    if (!HasUV(instanceIndex))
        return float3(1, 1, 1);

    float2 uv = GetHitUV(instanceIndex, primitiveIndex, barycentrics);
    uint albedoTextureId = RTMaterials[PerInstanceDataBuffer[instanceIndex].RTMaterialIndex].AlbedoTextureId;
    return BindlessTextures[NonUniformResourceIndex(albedoTextureId)].SampleLevel(RTBilinearSampler, uv, mipLevel).rgb;
}

#endif