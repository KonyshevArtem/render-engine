#include "raytracing_common.h"
#include "probes_common.h"
#include "../common/lighting.h"

RWTexture2D<float3> OutProbeTempLightAtlas : register(u0);
RWTexture2D<float> OutProbeTempDepthAtlas : register(u1);

StructuredBuffer<uint> UpdateProbeIndices : register(t0, space1);

[numthreads(8, 8, 1)]
void computeMain(uint3 dtid : SV_DispatchThreadID)
{
    if (any(dtid.xy >= uint2(ProbesData.ProbesUpdatePerFrame, 1) * ProbesData.ProbeLightSize))
        return;

    uint2 localPixelCoord = dtid.xy % ProbesData.ProbeLightSize;
    uint tempProbeIndex = dtid.x / ProbesData.ProbeLightSize.x;
    uint globalProbeIndex = UpdateProbeIndices[tempProbeIndex];

    uint cascade = GetProbeCascadeIndex(globalProbeIndex);

    float2 uv = (float2(localPixelCoord) + 0.5) / ProbesData.ProbeLightSize;
    float3 direction = UVtoOctahedral(uv);
    float3 probeWorldPos = GetProbeWorldPosition(globalProbeIndex);

    RayDesc ray;
    ray.Origin = probeWorldPos;
    ray.Direction = direction;
    ray.TMin = 0.01;
    ray.TMax = GetProbeSpacing(cascade) * 10;

    RayQuery<RAY_FLAG_FORCE_OPAQUE> query;

    query.TraceRayInline(RTScene, RAY_FLAG_NONE, 0xFF, ray);
    while (query.Proceed()){}

    float maxDistance = GetProbeMaxRayDistance(cascade);

    float3 light;
    float distance;
    if (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    {
        if (query.CommittedTriangleFrontFace())
        {
            float3 hitPos = ray.Origin + ray.Direction * query.CommittedRayT();
            uint instanceIndex = query.CommittedInstanceIndex();
            uint primitiveIndex = query.CommittedPrimitiveIndex();
            float3 hitNormal = GetHitWorldNormal(instanceIndex, primitiveIndex, query.CommittedWorldToObject3x4());
            float3 albedo = GetHitAlbedo(instanceIndex, primitiveIndex, query.CommittedTriangleBarycentrics(), 4);

            light = getLightPBR(hitPos, hitNormal, albedo, 1, 0, probeWorldPos);
            distance = min(maxDistance, query.CommittedRayT());
        }
        else
        {
            light = float3(0, 0, 0);
            distance = -min(maxDistance, query.CommittedRayT() * 0.2);
        }
    }
    else
    {
        light = SampleReflectionCube(direction, 0);
        distance = maxDistance;
    }

    uint2 pixelCoord = GetTempAtlasPixelCoord(tempProbeIndex) + localPixelCoord;
    OutProbeTempLightAtlas[pixelCoord] = light;
    OutProbeTempDepthAtlas[pixelCoord] = distance;
}