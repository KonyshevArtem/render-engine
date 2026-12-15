#include "raytracing_common.h"
#include "../common/lighting.h"
#include "../common/helper_functions.h"

Texture2D<float> DepthTexture : register(t0);
Texture2D<float4> NormalTexture : register(t1);
// t3-t10 hold global textures, among them the probe atlases that light the hits
Texture2D<float2> BlueNoise : register(t11);

// Incoming radiance along one ray per pixel. Alpha is 1 where a ray was traced and 0 for sky pixels
RWTexture2D<float4> OutDiffuse : register(u0);

cbuffer RaytracedDiffuseData : register(b0)
{
    uint2 TargetSize;
    float2 InvTargetSize;

    float MaxDistance;
    float AlbedoMipLevel;
    // Width and height of the square BlueNoise texture
    uint BlueNoiseSize;
    float Padding0;

    uint2 NoiseOffset;
    float2 Padding1;
};

// Cosine-weighted direction in the hemisphere around normal. With this distribution the average radiance
// of the rays is irradiance / PI, the same quantity the probes store, so it can replace them directly
float3 SampleCosineHemisphere(float3 normal, float2 random)
{
    float3 up = abs(normal.y) < 0.999 ? float3(0, 1, 0) : float3(1, 0, 0);
    float3 tangent = normalize(cross(up, normal));
    float3 bitangent = cross(normal, tangent);

    float radius = sqrt(random.x);
    float sinPhi, cosPhi;
    sincos(random.y * 2 * PI, sinPhi, cosPhi);

    float3 direction = tangent * (radius * cosPhi) + bitangent * (radius * sinPhi) + normal * sqrt(saturate(1 - random.x));
    return normalize(direction);
}

// Light arriving along a ray that hit nothing within MaxDistance comes from beyond its end point
float3 GetMissLight(float3 rayEnd, float3 direction)
{
#ifdef PROBE_GI
    // Irradiance of a surface at the end point facing along the ray: the light coming from further along it
    return SampleProbeGI(rayEnd, direction, 0);
#else
    return _AmbientLight;
#endif
}

[numthreads(8, 8, 1)]
void computeMain(uint3 dtid : SV_DispatchThreadID)
{
    if (any(dtid.xy >= TargetSize))
        return;

    float depth = DepthTexture.Load(int3(dtid.xy, 0));
    if (depth == 1)
    {
        OutDiffuse[dtid.xy] = float4(0, 0, 0, 0);
        return;
    }

    float2 clipPos = PixelToClipPosition(dtid.xy, InvTargetSize);
    float3 worldPos = ClipToWorldPosition(float3(clipPos, depth), _InvVPMatrix);
    float3 normal = normalize(NormalTexture.Load(int3(dtid.xy, 0)).xyz * 2 - 1);
    float cameraDist = distance(_CameraPosWS, worldPos);

    float2 random = BlueNoise.Load(int3((dtid.xy + NoiseOffset) % BlueNoiseSize, 0));
    float3 direction = SampleCosineHemisphere(normal, random);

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

            // Hit surfaces are lit like in probe tracing, viewed from the traced point
            light = getLightPBR(hitPos, hitNormal, albedo, 1, 0, worldPos);
        }
        else
        {
            // Inside geometry
            light = float3(0, 0, 0);
        }
    }
    else
    {
        light = GetMissLight(ray.Origin + ray.Direction * ray.TMax, direction);
    }

    OutDiffuse[dtid.xy] = float4(light, 1);
}
