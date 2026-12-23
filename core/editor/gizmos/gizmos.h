#if RENDER_ENGINE_EDITOR

#ifndef RENDER_ENGINE_GIZMOS_H
#define RENDER_ENGINE_GIZMOS_H

#include "graphics/render_queue/render_queue.h"
#include "vector2/vector2.h"
#include "vector3/vector3.h"
#include "vector4/vector4.h"

#include <vector>
#include <memory>

struct Matrix4x4;
class DrawableGeometry;

namespace Gizmos
{
    enum class GizmoType
    {
        WIRE_CUBE,
        FRUSTUM,
        RECT,
        ARROW,
        ARROW_CUBE,
        DISK,
    };

    void DrawWireCube(const Matrix4x4& matrix, const Vector4& color = Vector4(1, 1, 1, 1));
    void DrawFrustum(const Matrix4x4& matrix, const Vector4& color = Vector4(1, 1, 1, 1));
    void DrawRect(const Vector2& min, const Vector2& max, const Vector4& color = Vector4(1, 1, 1, 1));
    // Size is the arrow length in world units. Arrows are drawn on top of the scene, even if 3D gizmos are disabled
    void DrawArrow(const Vector3& position, const Vector3& direction, float size, const Vector4& color = Vector4(1, 1, 1, 1));

    // Same as DrawArrow, but with a cube instead of the arrow head
    void DrawArrowCube(const Vector3& position, const Vector3& direction, float size, const Vector4& color = Vector4(1, 1, 1, 1));

    // Disk with a hole in the middle. The normal is the axis of the disk, the radius is in world units. Disks are drawn on top of the scene like arrows
    void DrawDisk(const Vector3& position, const Vector3& normal, float radius, const Vector4& color = Vector4(1, 1, 1, 1));

    // Geometries and model matrices DrawArrow, DrawArrowCube and DrawDisk use, for drawing the same gizmos in other passes
    std::shared_ptr<DrawableGeometry> GetArrowGeometry();
    std::shared_ptr<DrawableGeometry> GetArrowCubeGeometry();
    std::shared_ptr<DrawableGeometry> GetDiskGeometry();
    Matrix4x4 GetArrowMatrix(const Vector3& position, const Vector3& direction, float size);
    Matrix4x4 GetDiskMatrix(const Vector3& position, const Vector3& normal, float radius);

    void Init();
    const std::vector<RenderQueue::Item>& Get3DGizmosToDraw();
    const std::vector<RenderQueue::Item>& Get2DGizmosToDraw();
    void ClearGizmos();

    bool IsEnabled2D();
    bool IsEnabled3D();
} // namespace Gizmos

#endif

#endif