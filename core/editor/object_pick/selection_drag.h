#ifndef RENDER_ENGINE_SELECTION_DRAG_H
#define RENDER_ENGINE_SELECTION_DRAG_H

#if RENDER_ENGINE_EDITOR

#include "editor/gizmos/selection_axes.h"
#include "quaternion/quaternion.h"
#include "vector2/vector2.h"
#include "vector3/vector3.h"

#include <array>
#include <memory>
#include <vector>

struct RenderData;
class GameObject;

// Moves, rotates or scales the selected gameObjects along a world axis, depending on the SelectionAxes mode.
// - Moving keeps the point of the axis that was grabbed under the mouse
// - Rotating keeps the point of the disk that was grabbed under the mouse. A disk that is seen almost from the side is rolled
//   by moving the mouse along it instead. Each gameObject is rotated around its own position
// - Scaling multiplies the local scale: dragging by the length of the arrow away from the pivot doubles it. A scale only works along
//   local axes, so each gameObject is scaled along the one closest to the world axis, around its own position
class SelectionDrag
{
public:
    // Remembers the mouse ray and the transforms of the selected gameObjects. Mouse positions are in pixels of the rendered image,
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
        Quaternion StartRotation;
        Vector3 StartLocalScale;
        // Local axis closest to each world axis
        std::array<int, 3> LocalAxes;
    };

    SelectionAxes::Mode m_Mode = SelectionAxes::Mode::POSITION;
    Vector3 m_Pivot;
    float m_HandleSize = 0;
    Ray m_StartRay;
    std::vector<DraggedObject> m_Objects;

    // Angle in degrees around the axis between the grabbed point of the disk and the point under the mouse.
    // Returns false if the mouse doesn't point at the plane of the disk
    bool GetRotationAngle(const Ray& ray, const Vector3& axisDirection, float& outAngle) const;
    // True if the visible point of the disk that was grabbed is on the half behind the pivot
    bool IsDiskGrabbedBehindPivot(const Vector3& axisDirection) const;

    static Ray GetMouseRay(const RenderData& renderData, const Vector2& mousePosition);
    // Signed distance from the origin to the point of the axis closest to the ray. Returns false if the ray is almost parallel to the axis
    // or the closest point is behind the ray origin
    static bool GetDistanceAlongAxis(const Ray& ray, const Vector3& axisOrigin, const Vector3& axisDirection, float& outDistance);
    // Returns false if the ray is almost parallel to the plane or the plane is behind the ray origin
    static bool GetPointOnPlane(const Ray& ray, const Vector3& planePoint, const Vector3& planeNormal, Vector3& outPoint);
};

#endif // RENDER_ENGINE_EDITOR

#endif //RENDER_ENGINE_SELECTION_DRAG_H
