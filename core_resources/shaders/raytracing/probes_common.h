#ifndef PROBES_COMMON_H
#define PROBES_COMMON_H

#include "../common/global_defines.h"

#define PROBE_CASCADES_COUNT 2

struct ProbeCascadeData
{
    float3 GridCenter;
    float Spacing;

    int3 GridOffset;
    uint ProbeIndexOffset;
};

struct ProbeData
{
    uint3 ProbeGridSize;
    uint ProbesPerCascade;

    uint ProbesPerRow;
    uint ProbesCount;
    uint CascadesCount;
    uint ProbeLightSize;

    uint ProbesUpdatePerFrame;
    uint ProbeLightPaddedSize;
    float2 InvProbeAtlasSize;

    uint BlueNoiseSize;
    uint Padding0;
    uint Padding1;
    uint Padding2;

    ProbeCascadeData Cascades[PROBE_CASCADES_COUNT];
};

ConstantBuffer<ProbeData> ProbesData : register(PROBE_DATA);

bool IsProbeBlocked(float backfaceRatio)
{
    return backfaceRatio > 0.25;
}

float GetProbeSpacing(uint cascade)
{
    return ProbesData.Cascades[cascade].Spacing;
}

float GetProbeMaxRayDistance(uint cascade)
{
    return GetProbeSpacing(cascade) * 1.5 * 1.7320508;
}

// Probe indices are global: cascade = probeIndex / ProbesPerCascade, each cascade is stored in its own atlas array slice
uint GetProbeCascadeIndex(uint probeIndex)
{
    return min(probeIndex / ProbesData.ProbesPerCascade, ProbesData.CascadesCount - 1);
}

int3 PositiveMod(int3 a, int3 n)
{
    return ((a % n) + n) % n;
}

uint3 LocalToStorageGridIndex(int3 localGridIndex, uint cascade)
{
    return uint3(PositiveMod(localGridIndex + ProbesData.Cascades[cascade].GridOffset, int3(ProbesData.ProbeGridSize)));
}

int3 StorageToLocalGridIndex(uint3 storageGridIndex, uint cascade)
{
    return PositiveMod(int3(storageGridIndex) - ProbesData.Cascades[cascade].GridOffset, int3(ProbesData.ProbeGridSize));
}

uint3 ProbeIndexToGridIndex(uint probeIndex)
{
    probeIndex %= ProbesData.ProbesPerCascade;

    uint3 idx;
    idx.x = probeIndex % ProbesData.ProbeGridSize.x;
    idx.y = (probeIndex / ProbesData.ProbeGridSize.x) % ProbesData.ProbeGridSize.y;
    idx.z = probeIndex / (ProbesData.ProbeGridSize.x * ProbesData.ProbeGridSize.y);
    return idx;
}

float3 GetGridStartPos(uint cascade)
{
    float3 halfGridSize = float3(ProbesData.ProbeGridSize - 1) * GetProbeSpacing(cascade) * 0.5;
    return ProbesData.Cascades[cascade].GridCenter - halfGridSize;
}

float3 GetProbeWorldPositionFromLocal(int3 localGridIndex, uint cascade)
{
    return GetGridStartPos(cascade) + float3(localGridIndex) * GetProbeSpacing(cascade);
}

float3 GetProbeWorldPosition(uint probeIndex)
{
    uint cascade = GetProbeCascadeIndex(probeIndex);
    return GetProbeWorldPositionFromLocal(StorageToLocalGridIndex(ProbeIndexToGridIndex(probeIndex), cascade), cascade);
}

float3 WorldPosToLocalGridPos(float3 worldPos, uint cascade)
{
    return (worldPos - GetGridStartPos(cascade)) / GetProbeSpacing(cascade);
}

int3 WorldPosToLocalGridIndex(float3 worldPos, uint cascade)
{
    return clamp(int3(floor(WorldPosToLocalGridPos(worldPos, cascade))), 0, int3(ProbesData.ProbeGridSize) - 1);
}

// Distance in probe cells from the position to the closest outer row of probes of the cascade, negative outside of the cascade
float GetProbeCascadeEdgeDistance(float3 worldPos, uint cascade)
{
    float3 localGridPos = WorldPosToLocalGridPos(worldPos, cascade);
    float3 edgeDistance = min(localGridPos, float3(ProbesData.ProbeGridSize - 1) - localGridPos);
    return min(edgeDistance.x, min(edgeDistance.y, edgeDistance.z));
}

// True if all 8 probes surrounding the position belong to the cascade
bool IsInsideProbeCascade(float3 worldPos, uint cascade)
{
    return GetProbeCascadeEdgeDistance(worldPos, cascade) >= 0;
}

// Smallest cascade covering the position, falls back to the largest one.
// Between the one-before-last and the last row of probes the choice is dithered towards the next cascade with noise in [0, 1]
uint SelectProbeCascade(float3 worldPos, float noise)
{
    for (uint i = 0; i < ProbesData.CascadesCount - 1; ++i)
    {
        if (GetProbeCascadeEdgeDistance(worldPos, i) > noise)
            return i;
    }

    return ProbesData.CascadesCount - 1;
}

uint SelectProbeCascade(float3 worldPos)
{
    return SelectProbeCascade(worldPos, 0);
}

uint FlattenProbeGridIndex(uint3 gridIndex, uint cascade)
{
    return ProbesData.Cascades[cascade].ProbeIndexOffset + gridIndex.x + gridIndex.y * ProbesData.ProbeGridSize.x + gridIndex.z * ProbesData.ProbeGridSize.x * ProbesData.ProbeGridSize.y;
}

uint2 GetAtlasTilePixelCoord(uint tileIndex, bool addBorder)
{
    uint border = addBorder ? 1 : 0;
    uint2 tileCoord = uint2(tileIndex % ProbesData.ProbesPerRow, tileIndex / ProbesData.ProbesPerRow);
    return tileCoord * (ProbesData.ProbeLightPaddedSize + 2 * border) + border;
}

// Temp atlases are plain 2D textures indexed by update slot, without border
uint2 GetTempAtlasPixelCoord(uint tempProbeIndex)
{
    return GetAtlasTilePixelCoord(tempProbeIndex, false);
}

// xy - pixel coord of the probe tile inside its cascade slice, z - array slice
uint3 GetAtlasPixelCoord(uint probeIndex)
{
    uint cascade = GetProbeCascadeIndex(probeIndex);
    return uint3(GetAtlasTilePixelCoord(probeIndex % ProbesData.ProbesPerCascade, true), cascade);
}

float3 GetAtlasUV(uint3 atlasCoord, float2 localCoord)
{
    return float3((float2(atlasCoord.xy) + localCoord) * ProbesData.InvProbeAtlasSize, atlasCoord.z);
}

float SignNotZero(float v)
{
    return (v >= 0) ? 1.0 : -1.0;
}

float3 UVtoOctahedral(float2 uv) 
{
    float2 f = uv * 2.0 - 1.0;
    float3 n = float3(f.x, f.y, 1.0 - abs(f.x) - abs(f.y));

    if (n.z < 0.0)
        n.xy = (1.0 - abs(n.yx)) * float2(SignNotZero(n.x), SignNotZero(n.y));

    return normalize(n);
}

float2 OctahedralToUV(float3 n) 
{
    float3 absN = abs(n);
    n /= absN.x + absN.y + absN.z;

    float2 uv;
    if (n.z >= 0.0)
        uv = n.xy;
    else
    {
        uv.x = (1.0 - abs(n.y)) * SignNotZero(n.x);
        uv.y = (1.0 - abs(n.x)) * SignNotZero(n.y);
    }

    return uv * 0.5 + 0.5;
}

#endif