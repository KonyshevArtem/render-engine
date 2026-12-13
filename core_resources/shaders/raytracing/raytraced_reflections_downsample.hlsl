// Builds the next mip of the reflections texture with a 2x2 box filter.
// Both mips are bound as UAVs, so the whole texture stays in one resource state while the chain is built

RWTexture2D<float4> SourceMip : register(u0);
RWTexture2D<float4> DestinationMip : register(u1);

cbuffer DownsampleData : register(b0)
{
    uint2 SourceSize;
    uint2 DestinationSize;
};

[numthreads(8, 8, 1)]
void computeMain(uint3 dtid : SV_DispatchThreadID)
{
    if (any(dtid.xy >= DestinationSize))
        return;

    uint2 maxCoord = SourceSize - 1;
    uint2 sourceCoord = dtid.xy * 2;

    // Values are premultiplied by coverage, so a plain average keeps sky pixels from darkening the result
    float4 sum = SourceMip[min(sourceCoord, maxCoord)];
    sum += SourceMip[min(sourceCoord + uint2(1, 0), maxCoord)];
    sum += SourceMip[min(sourceCoord + uint2(0, 1), maxCoord)];
    sum += SourceMip[min(sourceCoord + uint2(1, 1), maxCoord)];

    DestinationMip[dtid.xy] = sum * 0.25;
}
