#ifndef RENDER_ENGINE_SELECTION_DRAG_H
#define RENDER_ENGINE_SELECTION_DRAG_H

#if RENDER_ENGINE_EDITOR

#include "vector2/vector2.h"
#include "vector3/vector3.h"

#include <memory>
#include <vector>

struct RenderData;
class GameObject;

// Moves the selected gameObjects along a world axis, keeping the point of the axis that was grabbed under the mouse
class SelectionDrag
{
public:
    // Remembers the mouse ray and the positions of the selected gameObjects. Mouse positions are in pixels of the rendered image,
    // with the origin at the top-left corner. Returns false if there is nothing to drag
    bool Begin(const RenderData& renderData, const Vector2& mousePosition);
    // Call before passes are prepared, because they read transforms from worker threads
    void Update(const RenderData& renderData, const Vector2& mousePosition, int axis);
    void End();

private:
    struct Ray
    {
        Vector3 Origin;
        Vector3 Direction;
    };

    struct DraggedObject
    {
        std::weak_ptr<GameObject> Object;
        Vector3 StartPosition;
    };

    Vector3 m_Pivot;
    Ray m_StartRay;
    std::vector<DraggedObject> m_Objects;

    static Ray GetMouseRay(const RenderData& renderData, const Vector2& mousePosition);
    // Signed distance from the origin to the point of the axis closest to the ray. Returns false if the ray is almost parallel to the axis
    // or the closest point is behind the ray origin
    static bool GetDistanceAlongAxis(const Ray& ray, const Vector3& axisOrigin, const Vector3& axisDirection, float& outDistance);
};

#endif // RENDER_ENGINE_EDITOR

#endif //RENDER_ENGINE_SELECTION_DRAG_H
