#include "raytracing_denoise_common.h"

// Accumulates noisy raytraced lighting (reflections, or diffuse with DIFFUSE defined) over frames. History is
// reprojected by the lit surface's position with the previous frame's camera, which smears sharp reflections
// as the camera moves. So the number of accumulated frames is limited by roughness: mirrors use only the current
// frame, rough surfaces and diffuse lighting the most frames.
// History is rejected where depth disagrees and clamped to the current neighbourhood to limit ghosting.

Texture2D<float4> NoisyLighting : register(t0); // alpha: 1 where traced, 0 for sky pixels
Texture2D<float> DepthTexture : register(t1);
Texture2D<float4> PrevHistory : register(t2);      // rgb: accumulated lighting, a: history length in frames
Texture2D<float> PrevDepthTexture : register(t3);
Texture2D<float4> AlbedoRoughnessTexture : register(t4); // unused with DIFFUSE

RWTexture2D<float4> OutHistory : register(u0);
RWTexture2D<float4> OutFiltered : register(u1);

cbuffer DenoiseTemporalData : register(b0)
{
    float4x4 PrevVPMatrix;
    float4x4 PrevInvVPMatrix;

    uint2 TargetSize;
    float2 InvTargetSize;

    float MaxHistoryLength;
    // Surfaces at least this rough can accumulate MaxHistoryLength frames
    float FullHistoryRoughness;
    uint ResetHistory;
    float Padding0;
};

// History is accepted when its depth is within this fraction of the expected depth, plus the local slope
static const float k_DepthTolerance = 0.02;
static const float k_DepthSlopeTolerance = 2.0;
// Width of the neighbourhood clamp, in standard deviations
static const float k_ClampSigma = 2.0;

float LoadCurrentViewDepth(int2 pixel)
{
    return LoadViewDepth(DepthTexture, _InvVPMatrix, pixel, TargetSize, InvTargetSize);
}

float4 LoadNoisy(int2 pixel)
{
    float4 value = NoisyLighting.Load(int3(ClampPixel(pixel, TargetSize), 0));
    return all(isfinite(value)) ? value : float4(0, 0, 0, 0);
}

bool SampleHistory(float3 worldPos, float depthTolerance, out float4 history)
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
        if (tap.a <= 0)
            continue;

        float tapDepth = LoadViewDepth(PrevDepthTexture, PrevInvVPMatrix, tapPixel, TargetSize, InvTargetSize);
        bool sameSurface = tapDepth > 0 && abs(tapDepth - expectedDepth) <= depthTolerance;
        if (!sameSurface)
            continue;

        history += bilinearWeights[i] * tap;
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
        OutFiltered[pixel] = float4(0, 0, 0, 0);
        return;
    }

    float4 current = LoadNoisy(pixel);
    float roughness = LoadDenoiseRoughness(AlbedoRoughnessTexture, pixel);
    float maxHistoryLength = lerp(1, MaxHistoryLength, saturate(roughness / max(FullHistoryRoughness, 1e-4)));

    float3 worldPos = PixelCenterToWorldPosition(pixel, depth, InvTargetSize);
    float viewDepth = DepthToViewDepth(_InvVPMatrix, pixel, depth, InvTargetSize);

    float depthSlope = GetViewDepthSlope(viewDepth,
        LoadCurrentViewDepth(pixel + int2(-1, 0)), LoadCurrentViewDepth(pixel + int2(1, 0)),
        LoadCurrentViewDepth(pixel + int2(0, -1)), LoadCurrentViewDepth(pixel + int2(0, 1)));
    float depthTolerance = viewDepth * k_DepthTolerance + depthSlope * k_DepthSlopeTolerance;

    float4 history;
    bool historyValid = ResetHistory == 0 && maxHistoryLength > 1 && SampleHistory(worldPos, depthTolerance, history);

    float3 lighting;
    float historyLength;
    if (historyValid)
    {
        // Moments of the noisy neighbourhood, sky pixels excluded
        float3 mean = 0;
        float3 moment2 = 0;
        float count = 0;
        [unroll]
        for (int y = -1; y <= 1; ++y)
        {
            [unroll]
            for (int x = -1; x <= 1; ++x)
            {
                float4 s = LoadNoisy(pixel + int2(x, y));
                mean += s.rgb * s.a;
                moment2 += s.rgb * s.rgb * s.a;
                count += s.a;
            }
        }
        // The centre pixel has geometry, so count is at least 1
        mean /= max(count, 1);
        moment2 /= max(count, 1);
        float3 sigma = sqrt(max(0, moment2 - mean * mean));

        float3 clampedHistory = clamp(history.rgb, mean - k_ClampSigma * sigma, mean + k_ClampSigma * sigma);

        historyLength = min(history.a + 1, maxHistoryLength);
        lighting = lerp(clampedHistory, current.rgb, 1.0 / historyLength);
    }
    else
    {
        historyLength = 1;
        lighting = current.rgb;
    }

    OutHistory[pixel] = float4(lighting, historyLength);
    OutFiltered[pixel] = float4(lighting, 1);
}
