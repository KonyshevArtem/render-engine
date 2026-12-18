#include "common/per_draw_data.h"
#include "common/camera_data.h"
#include "common/helper_functions.h"

// Depth of the rendered scene, to find the parts of selected objects that other objects cover
Texture2D<float> _CameraDepthTexture : register(t0);

// Relative to the distance. Selected objects are in the depth texture too, written by other shaders,
// so their own depth may differ slightly and must not read as covering them
static const float k_HiddenDepthBias = 0.1;

struct Attributes
{
    float3 PositionOS : POSITION;
};

float4 vertexMain(Attributes attributes) : SV_Position
{
    return mul(_VPMatrix, mul(_ModelMatrix, float4(attributes.PositionOS, 1)));
}

float4 fragmentMain(float4 positionCS : SV_Position) : SV_Target
{
    // Pixel coordinates and depth here follow the depth texture's own layout on every backend
    const float sceneDepth = _CameraDepthTexture.Load(int3(positionCS.xy, 0));
    const bool isHidden = LinearizeDepth(positionCS.z) > LinearizeDepth(sceneDepth) * (1 + k_HiddenDepthBias);
    return isHidden ? 0.5 : 1.0;
}
