#ifndef RAYTRACED_SHADOWS_DENOISE_COMMON_H
#define RAYTRACED_SHADOWS_DENOISE_COMMON_H

#include "../common/global_defines.h"
#include "../common/camera_data.h"

// History texture layout:
//   x: temporally accumulated shadow
//   y: temporally accumulated second moment, for the variance estimate
//   z: history length in frames, 0 for pixels without geometry
//   w: unused
// Depth for history validation comes from the previous frame's depth texture
#define HISTORY_SHADOW          x
#define HISTORY_MOMENT2         y
#define HISTORY_LENGTH          z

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

int2 ClampPixel(int2 pixel, uint2 targetSize)
{
    return clamp(pixel, int2(0, 0), int2(targetSize) - 1);
}

#endif
