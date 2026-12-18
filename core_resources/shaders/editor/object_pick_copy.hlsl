#include "../common/global_defines.h"

Texture2D<uint> _ObjectIdTexture : register(t0);
RWStructuredBuffer<uint> _PickedObjectId : register(u0, space1);

cbuffer ObjectPickCopyData : register(b0)
{
    // In pixels, with the origin at the top-left corner
    uint2 _PickPosition;
    uint2 _TextureSize;
};

// Copies the object id under the cursor into a buffer that is then copied to a readback buffer
[numthreads(1, 1, 1)]
void computeMain()
{
    uint2 pixel = _PickPosition;
#if !SCREEN_UV_UPSIDE_DOWN
    // OpenGL textures are stored bottom-up
    pixel.y = _TextureSize.y - pixel.y - 1;
#endif

    _PickedObjectId[0] = _ObjectIdTexture.Load(int3(pixel, 0));
}
