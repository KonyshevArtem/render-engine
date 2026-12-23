#ifndef RENDER_ENGINE_SELECTION_AXES_H
#define RENDER_ENGINE_SELECTION_AXES_H

#if RENDER_ENGINE_EDITOR

#include "vector3/vector3.h"
#include "vector4/vector4.h"

#include <vector>

struct RenderData;

// World axis arrows of the selected gameObjects. Shared by the pass that draws the arrows and the pass that picks them,
// so that both use the same arrows
namespace SelectionAxes
{
    // What dragging an arrow changes. Position arrows have a regular head, scale arrows have a cube
    enum class Mode
    {
        POSITION,
        SCALE
    };

    Mode GetMode();
    void SetMode(Mode mode);

    struct Arrow
    {
        // 0 - X, 1 - Y, 2 - Z
        int Axis;
        Vector3 Position;
        Vector3 Direction;
        Vector4 Color;
        // Length in world units
        float Size;
    };

    Vector3 GetAxisDirection(int axis);

    // Average position of the selected gameObjects that are active. Returns false if there are none
    bool GetPivot(Vector3& outPivot);

    // Arrows have a constant size on screen. They are sorted from the farthest to the closest, because they are drawn without a depth test.
    // Empty if nothing is selected or the pivot is behind the camera
    std::vector<Arrow> GetArrows(const RenderData& renderData);
}

#endif // RENDER_ENGINE_EDITOR

#endif //RENDER_ENGINE_SELECTION_AXES_H
