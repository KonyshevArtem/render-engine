#ifndef RENDER_ENGINE_SELECTION_AXES_H
#define RENDER_ENGINE_SELECTION_AXES_H

#if RENDER_ENGINE_EDITOR

#include "vector3/vector3.h"
#include "vector4/vector4.h"

#include <vector>

struct RenderData;

// Handles for the world axes of the selected gameObjects. Shared by the pass that draws the handles and the pass that picks them,
// so that both use the same handles
namespace SelectionAxes
{
    // What dragging a handle changes. Handles are arrows for position, disks around the axes for rotation and arrows with a cube for scale
    enum class Mode
    {
        POSITION,
        ROTATION,
        SCALE
    };

    Mode GetMode();
    void SetMode(Mode mode);

    struct Handle
    {
        // 0 - X, 1 - Y, 2 - Z
        int Axis;
        Vector3 Position;
        Vector3 Direction;
        Vector4 Color;
        // Length of an arrow or radius of a disk in world units
        float Size;
    };

    Vector3 GetAxisDirection(int axis);

    // Average position of the selected gameObjects that are active. Returns false if there are none
    bool GetPivot(Vector3& outPivot);

    // Handles have a constant size on screen. They are sorted in the order they have to be drawn, because they are drawn without a depth test:
    // arrows from the farthest to the closest, disks from the one that faces the camera to the thinnest one on screen.
    // Empty if nothing is selected or the pivot is behind the camera
    std::vector<Handle> GetHandles(const RenderData& renderData);
}

#endif // RENDER_ENGINE_EDITOR

#endif //RENDER_ENGINE_SELECTION_AXES_H
