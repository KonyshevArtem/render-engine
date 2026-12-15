#include "raytracing_denoise_common.h"

// One iteration of an edge-aware a-trous filter (5x5 B3-spline kernel, taps StepSize pixels apart).
// Filters raytraced lighting: reflections, or diffuse with DIFFUSE defined.
// Rough surfaces scatter their rays the widest, so the blur radius grows with roughness:
// a pixel takes this iteration's result in full while roughness * BlurRadius covers StepSize, and keeps its
// input on mirrors. Diffuse lighting is filtered like roughness 1.
// Depth, normal and roughness weights keep the blur on the same surface.

Texture2D<float4> InputLighting : register(t0); // alpha: 1 where traced, 0 for sky pixels
Texture2D<float> DepthTexture : register(t1);
Texture2D<float4> NormalTexture : register(t2);
Texture2D<float4> AlbedoRoughnessTexture : register(t3); // unused with DIFFUSE

RWTexture2D<float4> OutLighting : register(u0);

cbuffer DenoiseSpatialData : register(b0)
{
    uint2 TargetSize;
    int StepSize;
    // Blur radius in pixels for roughness 1
    float BlurRadius;

    float2 InvTargetSize;
    float2 Padding0;
};

static const float k_DepthSigma = 1.0;
static const float k_NormalPower = 32.0;
static const float k_RoughnessSigma = 0.05;

// The GBuffer can hold NaN or zero normals (e.g. normal-map texels with length > 1 make
// unpackNormal take the sqrt of a negative number). Those come back as a zero vector.
float3 LoadNormal(int2 pixel)
{
    float3 normal = NormalTexture.Load(int3(pixel, 0)).xyz * 2 - 1;
    float lengthSq = dot(normal, normal);
    // Written so that NaN fails the test
    return lengthSq > 1e-6 ? normal * rsqrt(lengthSq) : float3(0, 0, 0);
}

float LoadRoughness(int2 pixel)
{
    return LoadDenoiseRoughness(AlbedoRoughnessTexture, pixel);
}

float4 LoadInput(int2 pixel)
{
    float4 value = InputLighting.Load(int3(pixel, 0));
    return all(isfinite(value)) ? value : float4(0, 0, 0, 0);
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

    float4 center = LoadInput(pixel);
    float centerDepth = LoadCurrentViewDepth(pixel);
    float centerRoughness = LoadRoughness(pixel);
    float blurAmount = saturate(centerRoughness * BlurRadius / StepSize);
    if (centerDepth < 0 || blurAmount <= 0)
    {
        OutLighting[pixel] = center;
        return;
    }

    float3 centerNormal = LoadNormal(pixel);
    // Without a usable centre normal, only depth and roughness stop the filter
    bool useNormalWeight = dot(centerNormal, centerNormal) > 0.5;

    float depthSlope = GetViewDepthSlope(centerDepth,
        LoadCurrentViewDepth(pixel + int2(-1, 0)), LoadCurrentViewDepth(pixel + int2(1, 0)),
        LoadCurrentViewDepth(pixel + int2(0, -1)), LoadCurrentViewDepth(pixel + int2(0, 1)));

    const float kernel[3] = { 3.0 / 8.0, 1.0 / 4.0, 1.0 / 16.0 };

    float weightSum = 0;
    float3 sum = 0;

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

            float4 tap = LoadInput(tapPixel);

            float depthWeight = exp(-abs(tapDepth - centerDepth) / (k_DepthSigma * depthSlope * length(float2(offset)) + centerDepth * 1e-3));
            // A tap with an invalid normal gets 0 here, unless the centre has none either
            float normalWeight = useNormalWeight ? pow(saturate(dot(centerNormal, LoadNormal(tapPixel))), k_NormalPower) : 1;
            float roughnessWeight = exp(-abs(LoadRoughness(tapPixel) - centerRoughness) / k_RoughnessSigma);

            float weight = kernel[abs(x)] * kernel[abs(y)] * depthWeight * normalWeight * roughnessWeight * tap.a;

            weightSum += weight;
            sum += weight * tap.rgb;
        }
    }

    // The centre tap always has full edge weights, so this only guards against underflow
    if (weightSum <= 1e-6)
    {
        OutLighting[pixel] = center;
        return;
    }

    OutLighting[pixel] = float4(lerp(center.rgb, sum / weightSum, blurAmount), center.a);
}
