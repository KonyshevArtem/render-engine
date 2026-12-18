#include "../common/camera_data.h"

// Editor object picking: writes the id of the object that covers each pixel. Drawn one object at a time, without instancing
cbuffer ObjectIdData : register(b0)
{
    float4x4 _ObjectModelMatrix;

    uint _ObjectId;
    // Scalars, not a uint3: a uint3 at offset 68 has no std140 layout, so it could not be converted to GLSL
    uint _Padding0;
    uint _Padding1;
    uint _Padding2;
};

struct Attributes
{
    float3 PositionOS : POSITION;
};

float4 vertexMain(Attributes attributes) : SV_Position
{
    return mul(_VPMatrix, mul(_ObjectModelMatrix, float4(attributes.PositionOS, 1)));
}

uint fragmentMain() : SV_Target
{
    return _ObjectId;
}
