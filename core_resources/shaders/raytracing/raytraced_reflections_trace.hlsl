#include "raytracing_common.h"
#include "../common/lighting.h"
#include "../common/helper_functions.h"

Texture2D<float> DepthTexture : register(t0);
Texture2D<float4> NormalTexture : register(t1);

// Premultiplied by coverage: alpha is 0 for sky pixels, so they don't bleed into the mip chain
RWTexture2D<float4> OutReflections : register(u0);

cbuffer RaytracedReflectionsData : register(b0)
{
    uint2 TargetSize;
    float2 InvTargetSize;

    float MaxDistance;
    float AlbedoMipLevel;
    float2 Padding0;
};

[numthreads(8, 8, 1)]
void computeMain(uint3 dtid : SV_DispatchThreadID)
{
    if (any(dtid.xy >= TargetSize))
        return;

    float depth = DepthTexture.Load(int3(dtid.xy, 0));
    if (depth == 1)
    {
        OutReflections[dtid.xy] = float4(0, 0, 0, 0);
        return;
    }

    float2 clipPos = PixelToClipPosition(dtid.xy, InvTargetSize);
    float3 worldPos = ClipToWorldPosition(float3(clipPos, depth), _InvVPMatrix);
    float3 normal = normalize(NormalTexture.Load(int3(dtid.xy, 0)).xyz * 2 - 1);

    float3 toCamera = _CameraPosWS - worldPos;
    float cameraDist = length(toCamera);
    float3 viewDir = toCamera / cameraDist;

    // Same normal the deferred pass shades with, so the reflection never points into the surface
    normal = ClampNormalToViewHemisphere(normal, viewDir);
    float3 direction = reflect(-viewDir, normal);

    RayDesc ray;
    ray.Origin = worldPos + normal * cameraDist * 0.002;
    ray.Direction = direction;
    ray.TMin = 0.01;
    ray.TMax = MaxDistance;

    RayQuery<RAY_FLAG_FORCE_OPAQUE> query;
    query.TraceRayInline(RTScene, RAY_FLAG_NONE, 0xFF, ray);
    while (query.Proceed()){}

    float3 light;
    if (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    {
        if (query.CommittedTriangleFrontFace())
        {
            float3 hitPos = ray.Origin + ray.Direction * query.CommittedRayT();
            uint instanceIndex = query.CommittedInstanceIndex();
            uint primitiveIndex = query.CommittedPrimitiveIndex();
            float3 hitNormal = GetHitWorldNormal(instanceIndex, primitiveIndex, query.CommittedWorldToObject3x4());
            float3 albedo = GetHitAlbedo(instanceIndex, primitiveIndex, query.CommittedTriangleBarycentrics(), AlbedoMipLevel);

            // Hit surfaces are lit like in probe tracing, viewed from the reflecting point
            light = getLightPBR(hitPos, hitNormal, albedo, 1, 0, worldPos);
        }
        else
        {
            light = float3(0, 0, 0);
        }
    }
    else
    {
        light = SampleReflectionCube(direction, 0);
    }

    OutReflections[dtid.xy] = float4(light, 1);
}
