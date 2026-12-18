#include "common/global_defines.h"

cbuffer OutlineData : register(b0)
{
    float4 _Color;

    float2 _InvTextureSize;
    float2 Padding0;
};

struct Attributes
{
    float3 PositionOS   : POSITION;
    float2 TexCoord     : TEXCOORD;
};

struct Varyings
{
    float4 PositionCS     : SV_Position;
    float2 Uv             : TEXCOORD0;
};

Texture2D _BlitTexture : register(t0);
SamplerState sampler_BlitTexture : register(s0);

Varyings vertexMain(Attributes attributes)
{
    Varyings vars;
    vars.PositionCS = float4(attributes.PositionOS, 1);
    vars.Uv = attributes.TexCoord;
#if SCREEN_UV_UPSIDE_DOWN
    vars.Uv.y = 1 - vars.Uv.y;
#endif
    return vars;
}

float4 fragmentMain(Varyings vars) : SV_Target
{
    float a0 = _BlitTexture.Sample(sampler_BlitTexture, vars.Uv + _InvTextureSize * float2(2, 0)).r;
    float a1 = _BlitTexture.Sample(sampler_BlitTexture, vars.Uv + _InvTextureSize * float2(-2, 0)).r;
    float a2 = _BlitTexture.Sample(sampler_BlitTexture, vars.Uv + _InvTextureSize * float2(0, 2)).r;
    float a3 = _BlitTexture.Sample(sampler_BlitTexture, vars.Uv + _InvTextureSize * float2(0, -2)).r;
    float maxAlpha = max(a0, max(a1, max(a2, a3)));
    maxAlpha = maxAlpha > 0.01 ? 1 : 0;

    float center = _BlitTexture.Sample(sampler_BlitTexture, vars.Uv).r;
    float alpha = center > 0.01 ? 1 : 0;
    float diff = max(maxAlpha - alpha, 0.0);
    if (diff < 0.01)
        discard;

    float4 color = _Color;
    // The silhouette is 0.5 where the selected object is hidden, so outlines of hidden parts come out dimmer
    if (a0 < 0.75 && a1 < 0.75 && a2 < 0.75 && a3 < 0.75)
        color.rgb *= 0.5;
    
    return color;
}
