#if RENDER_ENGINE_EDITOR

#include "selection_drag.h"
#include "editor/hierarchy.h"
#include "gameObject/gameObject.h"
#include "graphics/render_data.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <unordered_set>

namespace SelectionDragLocal
{
    // Squared sine of the smallest angle between the mouse ray and the axis, about 1 degree
    constexpr float k_MinAxisAngleSinSqr = 0.0003f;

    // Sine of the angle between the view direction and the plane of the disk, below which the disk is seen almost from the side, about 11.5 degrees
    constexpr float k_MinDiskFacing = 0.2f;
    constexpr float k_MinPlaneAngleSin = 0.001f;

    // Size of the disk model relative to its radius
    constexpr float k_DiskHoleRadius = 0.8f;
    constexpr float k_DiskHalfThickness = 0.025f;

    constexpr float k_RadToDeg = 180.0f / std::numbers::pi_v<float>;

    // Keeps the matrices of scaled gameObjects invertible
    constexpr float k_MinScaleFactor = 0.01f;

    bool HasSelectedParent(const std::shared_ptr<GameObject>& gameObject)
    {
        const std::unordered_set<std::shared_ptr<GameObject>>& selectedGameObjects = Hierarchy::GetSelectedGameObjects();
        for (std::shared_ptr<GameObject> parent = gameObject->GetParent(); parent; parent = parent->GetParent())
        {
            if (selectedGameObjects.contains(parent))
                return true;
        }

        return false;
    }

    // Finds the local axis closest to each world axis. Every local axis is used once, so all of them can be scaled for any rotation
    std::array<int, 3> GetClosestLocalAxes(const Matrix4x4& localToWorldMatrix)
    {
        // Keeps the order of the axes when several are equally close, for example after a 45 degrees rotation
        constexpr float tolerance = 0.001f;

        std::array<int, 3> localAxes = { 0, 1, 2 };
        std::array<int, 3> closestAxes = localAxes;
        float maxAlignment = 0;
        do
        {
            float alignment = 0;
            for (int worldAxis = 0; worldAxis < 3; ++worldAxis)
            {
                const Vector3 localDirection = Vector3(localToWorldMatrix * SelectionAxes::GetAxisDirection(localAxes[worldAxis]).ToVector4(0)).Normalize();
                alignment += std::abs(Vector3::Dot(localDirection, SelectionAxes::GetAxisDirection(worldAxis)));
            }

            if (alignment > maxAlignment + tolerance)
            {
                maxAlignment = alignment;
                closestAxes = localAxes;
            }
        }
        while (std::next_permutation(localAxes.begin(), localAxes.end()));

        return closestAxes;
    }

    // Matrices are updated on first use, and passes use them from several threads
    void ValidateMatrices(const std::shared_ptr<GameObject>& gameObject)
    {
        if (!gameObject)
            return;

        gameObject->GetLocalToWorldMatrix();
        for (const std::shared_ptr<GameObject>& child : gameObject->Children)
            ValidateMatrices(child);
    }
}

bool SelectionDrag::Begin(const RenderData& renderData, const Vector2& mousePosition)
{
    m_Objects.clear();

    const std::vector<SelectionAxes::Handle> handles = SelectionAxes::GetHandles(renderData);
    if (handles.empty())
        return false;

    m_Mode = SelectionAxes::GetMode();
    m_Pivot = handles.front().Position;
    m_HandleSize = handles.front().Size;
    m_StartRay = GetMouseRay(renderData, mousePosition);

    for (const std::shared_ptr<GameObject>& go : Hierarchy::GetSelectedGameObjects())
    {
        // Children are transformed together with their parents
        if (!go || !go->IsActiveInHierarchy() || SelectionDragLocal::HasSelectedParent(go))
            continue;

        m_Objects.push_back({ go, go->GetPosition(), go->GetRotation(), go->GetLocalScale(), SelectionDragLocal::GetClosestLocalAxes(go->GetLocalToWorldMatrix()) });
    }

    return true;
}

void SelectionDrag::Update(const RenderData& renderData, const Vector2& mousePosition, int axis)
{
    const Vector3 direction = SelectionAxes::GetAxisDirection(axis);
    const Ray ray = GetMouseRay(renderData, mousePosition);

    if (m_Mode == SelectionAxes::Mode::ROTATION)
    {
        float angle;
        if (!GetRotationAngle(ray, direction, angle))
            return;

        const Quaternion rotation = Quaternion::AngleAxis(angle, direction);
        for (const DraggedObject& draggedObject : m_Objects)
        {
            const std::shared_ptr<GameObject> go = draggedObject.Object.lock();
            if (!go)
                continue;

            go->SetRotation(rotation * draggedObject.StartRotation);
            SelectionDragLocal::ValidateMatrices(go);
        }
        return;
    }

    // If the mouse doesn't point at any place on the axis, objects stay where they are
    float startDistance;
    float distance;
    if (!GetDistanceAlongAxis(m_StartRay, m_Pivot, direction, startDistance) ||
        !GetDistanceAlongAxis(ray, m_Pivot, direction, distance))
        return;

    const Vector3 offset = direction * (distance - startDistance);
    const float scaleFactor = std::max(1 + (distance - startDistance) / m_HandleSize, SelectionDragLocal::k_MinScaleFactor);

    // Close to the vanishing point of the axis a small mouse movement is a huge distance, so don't let objects leave the camera range
    const float depth = (renderData.ViewMatrix * (m_Pivot + offset).ToVector4(1)).z;
    if (depth <= renderData.NearPlane || depth >= renderData.FarPlane)
        return;

    for (const DraggedObject& draggedObject : m_Objects)
    {
        const std::shared_ptr<GameObject> go = draggedObject.Object.lock();
        if (!go)
            continue;

        if (m_Mode == SelectionAxes::Mode::SCALE)
            go->SetLocalScale(draggedObject.StartLocalScale * (Vector3::One() + SelectionAxes::GetAxisDirection(draggedObject.LocalAxes[axis]) * (scaleFactor - 1)));
        else
            go->SetPosition(draggedObject.StartPosition + offset);
        SelectionDragLocal::ValidateMatrices(go);
    }
}

void SelectionDrag::End()
{
    m_Objects.clear();
}

bool SelectionDrag::GetRotationAngle(const Ray& ray, const Vector3& axisDirection, float& outAngle) const
{
    const Vector3 viewDirection = (m_Pivot - m_StartRay.Origin).Normalize();
    if (std::abs(Vector3::Dot(viewDirection, axisDirection)) < SelectionDragLocal::k_MinDiskFacing)
    {
        // The disk looks like a line, so a small mouse movement across it is a huge distance on its plane.
        // Use the movement along the line: the front of the disk moves along it, and the back moves the opposite way
        Vector3 tangent = Vector3::Cross(axisDirection, -viewDirection).Normalize();
        if (IsDiskGrabbedBehindPivot(axisDirection))
            tangent = -tangent;

        float startDistance;
        float distance;
        if (!GetDistanceAlongAxis(m_StartRay, m_Pivot, tangent, startDistance) || !GetDistanceAlongAxis(ray, m_Pivot, tangent, distance))
            return false;

        outAngle = (distance - startDistance) / m_HandleSize * SelectionDragLocal::k_RadToDeg;
        return true;
    }

    Vector3 startPoint;
    Vector3 point;
    if (!GetPointOnPlane(m_StartRay, m_Pivot, axisDirection, startPoint) || !GetPointOnPlane(ray, m_Pivot, axisDirection, point))
        return false;

    const Vector3 from = startPoint - m_Pivot;
    const Vector3 to = point - m_Pivot;
    outAngle = std::atan2(Vector3::Dot(Vector3::Cross(from, to), axisDirection), Vector3::Dot(from, to)) * SelectionDragLocal::k_RadToDeg;
    return true;
}

bool SelectionDrag::IsDiskGrabbedBehindPivot(const Vector3& axisDirection) const
{
    // Find where the ray crosses the side of the disk that is turned to the camera
    const Vector3 toCamera = m_StartRay.Origin - m_Pivot;
    const float side = Vector3::Dot(toCamera, axisDirection) < 0 ? -1.0f : 1.0f;
    const Vector3 sideCenter = m_Pivot + axisDirection * (side * SelectionDragLocal::k_DiskHalfThickness * m_HandleSize);

    Vector3 point;
    if (!GetPointOnPlane(m_StartRay, sideCenter, axisDirection, point))
        return false;

    // Through the hole only the inner wall of the back half is visible, and outside of the disk only the outer wall of the front half
    const Vector3 fromCenter = point - sideCenter;
    const float radius = fromCenter.Length() / m_HandleSize;
    return radius < SelectionDragLocal::k_DiskHoleRadius || (radius < 1 && Vector3::Dot(fromCenter, toCamera) < 0);
}

SelectionDrag::Ray SelectionDrag::GetMouseRay(const RenderData& renderData, const Vector2& mousePosition)
{
    const float clipX = mousePosition.x / renderData.Viewport.x * 2 - 1;
    const float clipY = 1 - mousePosition.y / renderData.Viewport.y * 2;

    const Matrix4x4 invViewMatrix = renderData.ViewMatrix.Invert();
    const Vector4 directionVS = Vector4(clipX / renderData.ProjectionMatrix.m00, clipY / renderData.ProjectionMatrix.m11, 1, 0);

    return { invViewMatrix.GetPosition(), Vector3(invViewMatrix * directionVS).Normalize() };
}

bool SelectionDrag::GetDistanceAlongAxis(const Ray& ray, const Vector3& axisOrigin, const Vector3& axisDirection, float& outDistance)
{
    const Vector3 toAxis = axisOrigin - ray.Origin;
    const float cosAngle = Vector3::Dot(ray.Direction, axisDirection);
    const float toAxisAlongRay = Vector3::Dot(toAxis, ray.Direction);
    const float toAxisAlongAxis = Vector3::Dot(toAxis, axisDirection);

    const float sinSqr = 1 - cosAngle * cosAngle;
    if (sinSqr < SelectionDragLocal::k_MinAxisAngleSinSqr)
        return false;

    const float distanceAlongRay = (toAxisAlongRay - cosAngle * toAxisAlongAxis) / sinSqr;
    if (distanceAlongRay <= 0)
        return false;

    outDistance = (cosAngle * toAxisAlongRay - toAxisAlongAxis) / sinSqr;
    return true;
}

bool SelectionDrag::GetPointOnPlane(const Ray& ray, const Vector3& planePoint, const Vector3& planeNormal, Vector3& outPoint)
{
    const float cosAngle = Vector3::Dot(ray.Direction, planeNormal);
    if (std::abs(cosAngle) < SelectionDragLocal::k_MinPlaneAngleSin)
        return false;

    const float distance = Vector3::Dot(planePoint - ray.Origin, planeNormal) / cosAngle;
    if (distance <= 0)
        return false;

    outPoint = ray.Origin + ray.Direction * distance;
    return true;
}

#endif
