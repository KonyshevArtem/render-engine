#ifndef RAYTRACING_DENOISE_COMMON_H
#define RAYTRACING_DENOISE_COMMON_H

#include "../common/global_defines.h"
#include "../common/camera_data.h"

// Screen-space helpers shared by the raytraced shadows and reflections denoisers

float2 PixelCenterToNdc(int2 pixel, float2 invTargetSize)
{
    float2 ndc = (float2(pixel) + 0.5) * invTargetSize * 2 - 1;
#if SCREEN_UV_UPSIDE_DOWN
    ndc.y = -ndc.y;
#endif
    return ndc;
}

float3 PixelCenterToWorldPosition(int2 pixel, float depth, float2 invTargetSize)
{
    float4 worldPos = mul(_InvVPMatrix, float4(PixelCenterToNdc(pixel, invTargetSize), depth, 1));
    return worldPos.xyz / worldPos.w;
}

// View-space depth (clip-space w) of a depth texture sample. Unprojecting gives h = invVP * ndc with
// world = h / h.w, so the point's clip-space position is ndc / h.w and its clip-space w is 1 / h.w
float DepthToViewDepth(float4x4 invVPMatrix, int2 pixel, float depth, float2 invTargetSize)
{
    return 1.0 / mul(invVPMatrix, float4(PixelCenterToNdc(pixel, invTargetSize), depth, 1)).w;
}

// View-space depth of a pixel in the given depth texture, negative where there is no geometry
float LoadViewDepth(Texture2D<float> depthTexture, float4x4 invVPMatrix, int2 pixel, uint2 targetSize, float2 invTargetSize)
{
    pixel = clamp(pixel, int2(0, 0), int2(targetSize) - 1);
    float depth = depthTexture.Load(int3(pixel, 0));
    if (depth >= 1)
        return -1;

    return DepthToViewDepth(invVPMatrix, pixel, depth, invTargetSize);
}

// Smallest depth step to a horizontal and to a vertical neighbour. One-sided differences
// keep silhouettes from looking like steep slopes. Neighbours without geometry pass a negative depth.
float GetViewDepthSlope(float center, float left, float right, float up, float down)
{
    const float noNeighbour = 1e9;
    float dx = min(left > 0 ? abs(left - center) : noNeighbour, right > 0 ? abs(right - center) : noNeighbour);
    float dy = min(up > 0 ? abs(up - center) : noNeighbour, down > 0 ? abs(down - center) : noNeighbour);

    dx = dx >= noNeighbour ? 0 : dx;
    dy = dy >= noNeighbour ? 0 : dy;
    return max(dx, dy);
}

// Rougher surfaces scatter their rays wider, so they get more temporal history and a wider blur.
// Diffuse lighting scatters over the whole hemisphere and is denoised like roughness 1
float LoadDenoiseRoughness(Texture2D<float4> albedoRoughnessTexture, int2 pixel)
{
#ifdef DIFFUSE
    return 1;
#else
    return saturate(albedoRoughnessTexture.Load(int3(pixel, 0)).w);
#endif
}

int2 ClampPixel(int2 pixel, uint2 targetSize)
{
    return clamp(pixel, int2(0, 0), int2(targetSize) - 1);
}

#endif
