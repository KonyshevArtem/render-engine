#include "../common/global_defines.h"
#include "../common/camera_data.h"
#include "../common/lighting.h"
#include "raytracing_common.h"

cbuffer Data : register(b0)
{
    uint2 TargetSize;
    uint Mode;
    float Padding0;
};

// Keep in sync with RaytracingPass::ExecutePrimaryRaysDebug
#define PRIMARY_RAYS_DEBUG_MODE_ALBEDO      0
#define PRIMARY_RAYS_DEBUG_MODE_INSTANCES   1
#define PRIMARY_RAYS_DEBUG_MODE_UV          2

float3 GetPixelWorldDirection(float2 pixelCoord)
{
    float2 ndc = pixelCoord / TargetSize * 2 - 1;
#if SCREEN_UV_UPSIDE_DOWN
    ndc.y *= -1;
#endif

    float4 near = mul(_InvVPMatrix, float4(ndc, 0, 1));
    float4 far = mul(_InvVPMatrix, float4(ndc, 1, 1));

    near = near / near.w;
    far = far / far.w;

    return normalize(far.xyz - near.xyz);
}

struct Attributes
{
    float3 positionOS : POSITION;
};

float4 vertexMain(Attributes attributes) : SV_Position
{
    return float4(attributes.positionOS.xyz, 1);
}

float4 fragmentMain(float4 pixelCoord : SV_Position) : SV_Target
{
    RayDesc ray;
    ray.Origin = _CameraPosWS;
    ray.Direction = GetPixelWorldDirection(pixelCoord.xy);
    ray.TMin = _NearClipPlane;
    ray.TMax = _FarClipPlane;

    RayQuery<RAY_FLAG_FORCE_OPAQUE> query;

    query.TraceRayInline(RTScene, RAY_FLAG_NONE, 0xFF, ray);
    while (query.Proceed()){}

    float3 colors[6] =
    {
        float3(1, 0, 0),
        float3(0, 1, 0),
        float3(0, 0, 1),
        float3(1, 1, 0),
        float3(1, 0, 1),
        float3(0, 0, 1)
    };

    if (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    {
        uint instanceIndex = query.CommittedInstanceIndex();
        uint primitiveIndex = query.CommittedPrimitiveIndex();
        float2 barycentrics = query.CommittedTriangleBarycentrics();

        if (Mode == PRIMARY_RAYS_DEBUG_MODE_UV)
        {
            if (!HasUV(instanceIndex))
                return float4(1, 0, 1, 1);

            float2 uv = GetHitUV(instanceIndex, primitiveIndex, barycentrics);
            return float4(frac(uv), 0, 1);
        }

        float3 albedo = Mode == PRIMARY_RAYS_DEBUG_MODE_INSTANCES
            ? colors[query.CommittedInstanceID() % 6].xyz
            : GetHitAlbedo(instanceIndex, primitiveIndex, barycentrics, 0);

        float3 worldPos = ray.Origin + ray.Direction * query.CommittedRayT();
        float3 worldNormal = GetHitWorldNormal(instanceIndex, primitiveIndex, query.CommittedWorldToObject3x4());

        float3 light = getLightPBR(worldPos, worldNormal, albedo, 1, 0, _CameraPosWS);
        return float4(light, 1);
    }
    
    return float4(0, 0, 0, 0);
}