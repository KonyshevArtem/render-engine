#include "raytraced_shadows_denoise_common.h"

// One iteration of an edge-aware a-trous filter (5x5 B3-spline kernel, taps StepSize pixels apart).
// Edges are kept by depth, normal and shadow-value weights; the value weight is scaled by the
// estimated variance, so converged areas and hard shadow edges stay sharp while noisy ones blur.

Texture2D<float2> InputShadow : register(t0); // x: shadow, y: variance
Texture2D<float> DepthTexture : register(t1);
Texture2D<float4> NormalTexture : register(t2);

RWTexture2D<float2> OutShadow : register(u0);

cbuffer ShadowsSpatialData : register(b0)
{
    uint2 TargetSize;
    int StepSize;
    float Padding0;

    float2 InvTargetSize;
    float2 Padding1;
};

static const float k_DepthSigma = 1.0;
static const float k_NormalPower = 64.0;
static const float k_ShadowSigma = 4.0;

// The GBuffer can hold NaN or zero normals (e.g. normal-map texels with length > 1 make
// unpackNormal take the sqrt of a negative number). Those come back as a zero vector.
float3 LoadNormal(int2 pixel)
{
    float3 normal = NormalTexture.Load(int3(pixel, 0)).xyz * 2 - 1;
    float lengthSq = dot(normal, normal);
    // Written so that NaN fails the test
    return lengthSq > 1e-6 ? normal * rsqrt(lengthSq) : float3(0, 0, 0);
}

bool IsValidNormal(float3 normal)
{
    return dot(normal, normal) > 0.5;
}

float2 LoadInput(int2 pixel)
{
    float2 value = InputShadow.Load(int3(pixel, 0));
    return all(isfinite(value)) ? value : float2(0, 0);
}

float LoadCurrentViewDepth(int2 pixel)
{
    return LoadViewDepth(DepthTexture, _InvVPMatrix, pixel, TargetSize, InvTargetSize);
}

[numthreads(8, 8, 1)]
void computeMain(uint3 dtid : SV_DispatchThreadID)
{
    if (any(dtid.xy >= TargetSize))
        return;

    int2 pixel = int2(dtid.xy);

    float2 center = LoadInput(pixel);
    float centerDepth = LoadCurrentViewDepth(pixel);
    if (centerDepth < 0)
    {
        OutShadow[pixel] = center;
        return;
    }

    float3 centerNormal = LoadNormal(pixel);
    // Without a usable centre normal, only depth and shadow value stop the filter
    bool useNormalWeight = IsValidNormal(centerNormal);

    // 3x3 gaussian over the variance makes the value weight less noisy
    float variance = 0;
    [unroll]
    for (int vy = -1; vy <= 1; ++vy)
    {
        [unroll]
        for (int vx = -1; vx <= 1; ++vx)
        {
            float weight = (vx == 0 ? 0.5 : 0.25) * (vy == 0 ? 0.5 : 0.25);
            variance += weight * LoadInput(ClampPixel(pixel + int2(vx, vy), TargetSize)).y;
        }
    }

    float depthSlope = GetViewDepthSlope(centerDepth,
        LoadCurrentViewDepth(pixel + int2(-1, 0)), LoadCurrentViewDepth(pixel + int2(1, 0)),
        LoadCurrentViewDepth(pixel + int2(0, -1)), LoadCurrentViewDepth(pixel + int2(0, 1)));

    float shadowSigma = k_ShadowSigma * sqrt(max(variance, 0)) + 1e-4;

    const float kernel[3] = { 3.0 / 8.0, 1.0 / 4.0, 1.0 / 16.0 };

    float weightSum = 0;
    float shadowSum = 0;
    float varianceSum = 0;

    [unroll]
    for (int y = -2; y <= 2; ++y)
    {
        [unroll]
        for (int x = -2; x <= 2; ++x)
        {
            int2 offset = int2(x, y) * StepSize;
            int2 tapPixel = pixel + offset;
            if (any(tapPixel < 0) || any(tapPixel >= int2(TargetSize)))
                continue;

            float tapDepth = LoadCurrentViewDepth(tapPixel);
            if (tapDepth < 0)
                continue;

            float2 tap = LoadInput(tapPixel);

            float depthWeight = exp(-abs(tapDepth - centerDepth) / (k_DepthSigma * depthSlope * length(float2(offset)) + centerDepth * 1e-3));
            // A tap with an invalid normal gets 0 here, unless the centre has none either
            float normalWeight = useNormalWeight ? pow(saturate(dot(centerNormal, LoadNormal(tapPixel))), k_NormalPower) : 1;
            float shadowWeight = exp(-abs(tap.x - center.x) / shadowSigma);

            float weight = kernel[abs(x)] * kernel[abs(y)] * depthWeight * normalWeight * shadowWeight;

            weightSum += weight;
            shadowSum += weight * tap.x;
            varianceSum += weight * weight * tap.y;
        }
    }

    // The centre tap always has full edge weights, so this only guards against underflow
    if (weightSum <= 1e-6)
    {
        OutShadow[pixel] = center;
        return;
    }

    OutShadow[pixel] = float2(shadowSum / weightSum, varianceSum / (weightSum * weightSum));
}
