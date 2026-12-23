#if RENDER_ENGINE_EDITOR

#include "selection_axes.h"
#include "editor/hierarchy.h"
#include "gameObject/gameObject.h"
#include "graphics/render_data.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace SelectionAxesLocal
{
    constexpr int k_AxesCount = 3;

    // Length of the arrows and radius of the disks relative to the viewport height
    constexpr float k_ScreenSize = 0.1f;

    SelectionAxes::Mode s_Mode = SelectionAxes::Mode::POSITION;
}

SelectionAxes::Mode SelectionAxes::GetMode()
{
    return SelectionAxesLocal::s_Mode;
}

void SelectionAxes::SetMode(Mode mode)
{
    SelectionAxesLocal::s_Mode = mode;
}

Vector3 SelectionAxes::GetAxisDirection(int axis)
{
    return Vector3(axis == 0 ? 1.0f : 0.0f, axis == 1 ? 1.0f : 0.0f, axis == 2 ? 1.0f : 0.0f);
}

bool SelectionAxes::GetPivot(Vector3& outPivot)
{
    Vector3 pivot;
    int objectsCount = 0;
    for (const std::shared_ptr<GameObject>& go : Hierarchy::GetSelectedGameObjects())
    {
        if (!go || !go->IsActiveInHierarchy())
            continue;

        pivot += go->GetPosition();
        ++objectsCount;
    }

    if (objectsCount == 0)
        return false;

    outPivot = pivot / static_cast<float>(objectsCount);
    return true;
}

std::vector<SelectionAxes::Handle> SelectionAxes::GetHandles(const RenderData& renderData)
{
    Vector3 pivot;
    if (!GetPivot(pivot))
        return {};

    const Matrix4x4 viewProjectionMatrix = renderData.ProjectionMatrix * renderData.ViewMatrix;

    // W in clip space is the distance from the camera along its forward vector
    const float depth = (viewProjectionMatrix * pivot.ToVector4(1)).w;
    if (depth <= renderData.NearPlane)
        return {};

    // The viewport is 2 * depth / m11 world units high at this depth
    const float size = SelectionAxesLocal::k_ScreenSize * 2 * depth / renderData.ProjectionMatrix.m11;

    std::vector<Handle> handles;
    handles.reserve(SelectionAxesLocal::k_AxesCount);
    for (int axis = 0; axis < SelectionAxesLocal::k_AxesCount; ++axis)
    {
        // X is red, Y is green, Z is blue
        const Vector3 direction = GetAxisDirection(axis);
        handles.push_back({ axis, pivot, direction, direction.ToVector4(1), size });
    }

    const Vector3 viewDirection = pivot - renderData.ViewMatrix.Invert().GetPosition();
    auto getOrder = [&viewProjectionMatrix, &viewDirection](const Handle& handle)
    {
        if (GetMode() == Mode::ROTATION)
            return std::abs(Vector3::Dot(handle.Direction, viewDirection));
        return (viewProjectionMatrix * handle.Direction.ToVector4(0)).w;
    };
    std::sort(handles.begin(), handles.end(), [&getOrder](const Handle& a, const Handle& b) { return getOrder(a) > getOrder(b); });

    return handles;
}

#endif
