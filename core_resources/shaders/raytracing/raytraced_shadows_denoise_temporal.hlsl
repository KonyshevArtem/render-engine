#include "raytraced_shadows_denoise_common.h"

// Accumulates the noisy shadow mask over frames. History is reprojected with the previous frame's
// camera only (no motion vectors), rejected where depth disagrees and clamped to the current
// neighbourhood so shadows of moving objects do not leave long trails.

Texture2D<float> NoisyShadowMask : register(t0);
Texture2D<float> DepthTexture : register(t1);
Texture2D<float4> PrevHistory : register(t2);
Texture2D<float> PrevDepthTexture : register(t3);

RWTexture2D<float4> OutHistory : register(u0);
RWTexture2D<float2> OutFiltered : register(u1); // x: shadow, y: variance

cbuffer ShadowsTemporalData : register(b0)
{
    float4x4 PrevVPMatrix;
    float4x4 PrevInvVPMatrix;

    uint2 TargetSize;
    float2 InvTargetSize;

    float MaxHistoryLength;
    uint ResetHistory;
    float2 Padding0;
};

// History is accepted when its depth is within this fraction of the expected depth, plus the local slope
static const float k_DepthTolerance = 0.02;
static const float k_DepthSlopeTolerance = 2.0;
// Width of the neighbourhood clamp, in standard deviations
static const float k_ClampSigma = 1.5;
// Below this many frames the temporal variance is unreliable and the spatial one is used
static const float k_MinFramesForTemporalVariance = 4;

float LoadCurrentViewDepth(int2 pixel)
{
    return LoadViewDepth(DepthTexture, _InvVPMatrix, pixel, TargetSize, InvTargetSize);
}

bool SampleHistory(float3 worldPos, float depthTolerance, out float3 history)
{
    history = 0;

    float4 prevClip = mul(PrevVPMatrix, float4(worldPos, 1));
    if (prevClip.w <= 0)
        return false;

    float2 prevNdc = prevClip.xy / prevClip.w;
    // Off screen, or not finite when w is tiny; written so that NaN fails the test.
    // Rejecting here also keeps huge values away from the float to int conversion below
    if (!all(abs(prevNdc) <= 1.1))
        return false;

#if SCREEN_UV_UPSIDE_DOWN
    prevNdc.y = -prevNdc.y;
#endif

    // Pixel-centre space, so integer coordinates land on texel centres
    float2 prevPixel = (prevNdc * 0.5 + 0.5) * float2(TargetSize) - 0.5;
    int2 basePixel = int2(floor(prevPixel));
    float2 f = prevPixel - float2(basePixel);

    const int2 offsets[4] = { int2(0, 0), int2(1, 0), int2(0, 1), int2(1, 1) };
    const float bilinearWeights[4] = { (1 - f.x) * (1 - f.y), f.x * (1 - f.y), (1 - f.x) * f.y, f.x * f.y };

    float expectedDepth = prevClip.w;
    float weightSum = 0;

    [unroll]
    for (uint i = 0; i < 4; ++i)
    {
        int2 tapPixel = basePixel + offsets[i];
        if (any(tapPixel < 0) || any(tapPixel >= int2(TargetSize)))
            continue;

        float4 tap = PrevHistory.Load(int3(tapPixel, 0));
        if (tap.HISTORY_LENGTH <= 0)
            continue;

        float tapDepth = LoadViewDepth(PrevDepthTexture, PrevInvVPMatrix, tapPixel, TargetSize, InvTargetSize);
        bool sameSurface = tapDepth > 0 && abs(tapDepth - expectedDepth) <= depthTolerance;
        if (!sameSurface)
            continue;

        history += bilinearWeights[i] * tap.xyz;
        weightSum += bilinearWeights[i];
    }

    if (weightSum < 0.01)
        return false;

    history /= weightSum;
    return true;
}

[numthreads(8, 8, 1)]
void computeMain(uint3 dtid : SV_DispatchThreadID)
{
    if (any(dtid.xy >= TargetSize))
        return;

    int2 pixel = int2(dtid.xy);

    float depth = DepthTexture.Load(int3(pixel, 0));
    if (depth >= 1)
    {
        OutHistory[pixel] = float4(0, 0, 0, 0);
        OutFiltered[pixel] = float2(0, 0);
        return;
    }

    float3 worldPos = PixelCenterToWorldPosition(pixel, depth, InvTargetSize);
    float viewDepth = DepthToViewDepth(_InvVPMatrix, pixel, depth, InvTargetSize);

    // Neighbourhood moments of the noisy input
    float neighbourhoodMean = 0;
    float neighbourhoodMoment2 = 0;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            float s = NoisyShadowMask.Load(int3(ClampPixel(pixel + int2(x, y), TargetSize), 0));
            neighbourhoodMean += s;
            neighbourhoodMoment2 += s * s;
        }
    }
    neighbourhoodMean /= 9;
    neighbourhoodMoment2 /= 9;

    float spatialVariance = max(0, neighbourhoodMoment2 - neighbourhoodMean * neighbourhoodMean);
    float spatialSigma = sqrt(spatialVariance);

    float current = NoisyShadowMask.Load(int3(pixel, 0));

    float depthSlope = GetViewDepthSlope(viewDepth,
        LoadCurrentViewDepth(pixel + int2(-1, 0)), LoadCurrentViewDepth(pixel + int2(1, 0)),
        LoadCurrentViewDepth(pixel + int2(0, -1)), LoadCurrentViewDepth(pixel + int2(0, 1)));
    float depthTolerance = viewDepth * k_DepthTolerance + depthSlope * k_DepthSlopeTolerance;

    float3 history;
    bool historyValid = ResetHistory == 0 && SampleHistory(worldPos, depthTolerance, history);

    float shadow;
    float moment2;
    float historyLength;
    if (historyValid)
    {
        float historyShadow = history.x;
        float historyMoment2 = history.y;

        float clampedShadow = clamp(historyShadow, neighbourhoodMean - k_ClampSigma * spatialSigma, neighbourhoodMean + k_ClampSigma * spatialSigma);
        // Shift the second moment with the mean so the history variance is kept
        historyMoment2 += clampedShadow * clampedShadow - historyShadow * historyShadow;

        historyLength = min(history.z + 1, MaxHistoryLength);
        float alpha = 1.0 / historyLength;
        shadow = lerp(clampedShadow, current, alpha);
        moment2 = lerp(historyMoment2, current * current, alpha);
    }
    else
    {
        historyLength = 1;
        shadow = current;
        moment2 = current * current;
    }

    float variance = historyLength < k_MinFramesForTemporalVariance ? spatialVariance : max(0, moment2 - shadow * shadow);

    OutHistory[pixel] = float4(shadow, moment2, historyLength, 0);
    OutFiltered[pixel] = float2(shadow, variance);
}
