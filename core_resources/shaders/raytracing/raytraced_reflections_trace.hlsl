#include "raytracing_common.h"
#include "../common/lighting.h"
#include "../common/helper_functions.h"

Texture2D<float> DepthTexture : register(t0);
Texture2D<float4> NormalTexture : register(t1);
Texture2D<float4> AlbedoRoughnessTexture : register(t2);
// t3-t10 hold global textures, among them the probe atlases that light the hits
Texture2D<float2> BlueNoise : register(t11);

// One noisy sample per pixel. Alpha is 1 where a reflection was traced and 0 for sky pixels
RWTexture2D<float4> OutReflections : register(u0);

cbuffer RaytracedReflectionsData : register(b0)
{
    uint2 TargetSize;
    float2 InvTargetSize;

    float MaxDistance;
    // Mips of the hit albedo for reflecting surfaces of roughness 0 and 1
    float AlbedoMinMip;
    float AlbedoMaxMip;
    // Radius of the cone base, one unit along the mirror direction, for roughness 1
    float ConeScale;

    uint2 NoiseOffset;
    // Width and height of the square BlueNoise texture
    uint BlueNoiseSize;
    float Padding1;
};

// Picks a direction through a random point of the cone base: a disk of radius coneRadius
// one unit along the mirror direction. Rays that end up below the surface are mirrored back above it
float3 SampleReflectionCone(float3 mirrorDirection, float3 normal, float coneRadius, float2 random)
{
    float3 up = abs(mirrorDirection.y) < 0.999 ? float3(0, 1, 0) : float3(1, 0, 0);
    float3 tangent = normalize(cross(up, mirrorDirection));
    float3 bitangent = cross(mirrorDirection, tangent);

    // sqrt keeps the points uniform over the disk area
    float radius = coneRadius * sqrt(random.x);
    float sinPhi, cosPhi;
    sincos(random.y * 2 * PI, sinPhi, cosPhi);

    float3 direction = normalize(mirrorDirection + (tangent * cosPhi + bitangent * sinPhi) * radius);

    float NdotD = dot(direction, normal);
    if (NdotD < 0)
        direction -= 2 * NdotD * normal;

    return direction;
}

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
    float roughness = saturate(AlbedoRoughnessTexture.Load(int3(dtid.xy, 0)).w);

    float3 toCamera = _CameraPosWS - worldPos;
    float cameraDist = length(toCamera);
    float3 viewDir = toCamera / cameraDist;

    // Same normal the deferred pass shades with, so the reflection never points into the surface
    normal = ClampNormalToViewHemisphere(normal, viewDir);
    float3 mirrorDirection = reflect(-viewDir, normal);

    float2 random = BlueNoise.Load(int3((dtid.xy + NoiseOffset) % BlueNoiseSize, 0));

    float3 direction = SampleReflectionCone(mirrorDirection, normal, roughness * ConeScale, random);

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
            // Rougher surfaces blur the reflection, so they can sample coarser albedo mips
            float albedoMip = lerp(AlbedoMinMip, AlbedoMaxMip, roughness);
            float3 albedo = GetHitAlbedo(instanceIndex, primitiveIndex, query.CommittedTriangleBarycentrics(), albedoMip);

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
