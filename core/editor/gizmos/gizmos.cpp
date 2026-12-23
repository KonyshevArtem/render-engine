#if RENDER_ENGINE_EDITOR

#include "gizmos.h"
#include "lines/lines.h"
#include "shader/shader.h"
#include "material/material.h"
#include "vector2/vector2.h"
#include "developer_console/developer_console.h"
#include "resources/resources.h"
#include "mesh/mesh.h"
#include "hash.h"

#include <mutex>
#include <unordered_map>

namespace GizmosLocal
{
    std::vector<Vector3> s_CubeCorners
    {
            { -1, -1, -1 },
            { -1, -1, 1 },
            { -1, 1, -1 },
            { -1, 1, 1 },
            { 1, -1, -1 },
            { 1, -1, 1 },
            { 1, 1, -1 },
            { 1, 1, 1 }
    };

    struct ColorHash
    {
        size_t operator()(const Vector4& color) const
        {
            const std::hash<float> hash;
            return Hash::Combine(Hash::Combine(Hash::Combine(hash(color.x), hash(color.y)), hash(color.z)), hash(color.w));
        }
    };

    struct ColorEqual
    {
        bool operator()(const Vector4& a, const Vector4& b) const
        {
            return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w;
        }
    };

    using MaterialsPerColor = std::unordered_map<Vector4, std::shared_ptr<Material>, ColorHash, ColorEqual>;

    bool s_IsEnabled2D;
    bool s_IsEnabled3D;
    std::shared_ptr<Lines> s_WireCubePrimitive;
    std::shared_ptr<Lines> s_WireRectPrimitive;
    std::shared_ptr<Mesh> s_ArrowMesh;
    std::shared_ptr<Mesh> s_ArrowCubeMesh;
    std::shared_ptr<Mesh> s_DiskMesh;
    std::vector<RenderQueue::Item> s_3DGizmosToDraw;
    std::vector<RenderQueue::Item> s_2DGizmosToDraw;

    std::shared_ptr<DrawableGeometry> GetGizmosGeometry(Gizmos::GizmoType gizmoType)
    {
        switch (gizmoType)
        {
            case Gizmos::GizmoType::WIRE_CUBE:
            case Gizmos::GizmoType::FRUSTUM:
                return s_WireCubePrimitive;
            case Gizmos::GizmoType::RECT:
                return s_WireRectPrimitive;
            case Gizmos::GizmoType::ARROW:
                return s_ArrowMesh;
            case Gizmos::GizmoType::ARROW_CUBE:
                return s_ArrowCubeMesh;
            case Gizmos::GizmoType::DISK:
                return s_DiskMesh;
        }

        return nullptr;
    }

    std::shared_ptr<Material> CreateGizmosMaterial(Gizmos::GizmoType gizmoType)
    {
        static const std::string shaderPath = "core_resources/shaders/gizmos";

        std::shared_ptr<Material> material;
        switch (gizmoType)
        {
            case Gizmos::GizmoType::WIRE_CUBE:
                return std::make_shared<Material>(Resources::LoadShader(shaderPath, {"_INSTANCING"}), "Wire Cube Gizmo");
            case Gizmos::GizmoType::FRUSTUM:
                return std::make_shared<Material>(Resources::LoadShader(shaderPath, {"_INSTANCING", "_FRUSTUM_GIZMO"}), "Frustum Gizmo");
            case Gizmos::GizmoType::RECT:
                material = std::make_shared<Material>(Resources::LoadShader(shaderPath, {"_INSTANCING"}), "Wire Rect Gizmo");
                material->DepthDescriptor = GraphicsBackendDepthDescriptor::AlwaysPass();
                return material;
            case Gizmos::GizmoType::ARROW:
            case Gizmos::GizmoType::ARROW_CUBE:
            case Gizmos::GizmoType::DISK:
                material = std::make_shared<Material>(Resources::LoadShader(shaderPath, {"_INSTANCING"}), "Selection Axes Gizmo");
                // Later passes read the scene depth, so these gizmos must not change it
                material->DepthDescriptor = GraphicsBackendDepthDescriptor::AlwaysPassNoWrite();
                return material;
        }

        return nullptr;
    }

    std::shared_ptr<Material> GetGizmosMaterial(Gizmos::GizmoType gizmoType, const Vector4& color)
    {
        static std::unordered_map<Gizmos::GizmoType, MaterialsPerColor> materials;
        static std::mutex materialsMutex;

        // 2D and 3D gizmos are drawn from different worker threads
        std::lock_guard<std::mutex> lock(materialsMutex);

        std::shared_ptr<Material>& material = materials[gizmoType][color];
        if (!material)
        {
            material = CreateGizmosMaterial(gizmoType);
            if (material)
                material->SetVector("_Color", color);
        }

        return material;
    }

    void DrawMesh(Gizmos::GizmoType gizmoType, const std::shared_ptr<Mesh>& mesh, const Vector3& direction, const Matrix4x4& matrix, const Vector4& color)
    {
        // The matrix can't be built for a zero direction
        if (!mesh || direction.Normalize().Length() == 0)
            return;

        RenderQueue::Item item;
        item.Geometry = GetGizmosGeometry(gizmoType);
        item.Material = GetGizmosMaterial(gizmoType, color);
        item.Matrix = matrix;
        item.AABB = item.Matrix * mesh->GetBounds();

        s_3DGizmosToDraw.push_back(item);
    }

    // Any vector that isn't parallel to the direction, for building a basis around it
    Vector3 GetUpVector(const Vector3& normalizedDirection)
    {
        return std::abs(normalizedDirection.y) < 0.99f ? Vector3(0, 1, 0) : Vector3(1, 0, 0);
    }

    // Rotates model axes to the axes of the basis. TBN transforms from world space to the basis, so it is transposed to get the opposite rotation
    Matrix4x4 GetBasisMatrix(const Vector3& position, const Vector3& right, const Vector3& up, const Vector3& forward, float size)
    {
        return Matrix4x4::Translation(position) * Matrix4x4::TBN(right, up, forward).Transpose() * Matrix4x4::Scale(Vector3(size, size, size));
    }
}

void Gizmos::DrawWireCube(const Matrix4x4& matrix, const Vector4& color)
{
    if (!GizmosLocal::s_IsEnabled3D)
        return;

    Vector3 points[8];
    for (int i = 0; i < 8; ++i)
        points[i] = matrix * GizmosLocal::s_CubeCorners[i].ToVector4(1);

    RenderQueue::Item item;
    item.Geometry = GizmosLocal::GetGizmosGeometry(GizmoType::WIRE_CUBE);
    item.Material = GizmosLocal::GetGizmosMaterial(GizmoType::WIRE_CUBE, color);
    item.Matrix = matrix;
    item.AABB = Bounds::FromPoints(std::span<Vector3>(&points[0], 8));

    GizmosLocal::s_3DGizmosToDraw.push_back(item);
}

void Gizmos::DrawFrustum(const Matrix4x4& matrix, const Vector4& color)
{
    if (!GizmosLocal::s_IsEnabled3D)
        return;

    Vector3 points[8];
    for (int i = 0; i < 8; ++i)
    {
        Vector4 point = matrix * GizmosLocal::s_CubeCorners[i].ToVector4(1);
        points[i] = point / point.w;
    }

    RenderQueue::Item item;
    item.Geometry = GizmosLocal::GetGizmosGeometry(GizmoType::FRUSTUM);
    item.Material = GizmosLocal::GetGizmosMaterial(GizmoType::FRUSTUM, color);
    item.Matrix = matrix;
    item.AABB = Bounds::FromPoints(std::span<Vector3>(&points[0], 8));

    GizmosLocal::s_3DGizmosToDraw.push_back(item);
}

void Gizmos::DrawRect(const Vector2& min, const Vector2& max, const Vector4& color)
{
    if (!GizmosLocal::s_IsEnabled2D)
        return;

    Vector3 min3 = Vector3(min.x, min.y, 0.5f);
    Vector3 max3 = Vector3(max.x, max.y, 0.5f);

    Matrix4x4 matrix = Matrix4x4::Translation(min3) * Matrix4x4::Scale(Vector3(max.x - min.x, max.y - min.y, 1));

    RenderQueue::Item item;
    item.Geometry = GizmosLocal::GetGizmosGeometry(GizmoType::RECT);
    item.Material = GizmosLocal::GetGizmosMaterial(GizmoType::RECT, color);
    item.Matrix = matrix;
    item.AABB = Bounds{min3, max3};

    GizmosLocal::s_2DGizmosToDraw.push_back(item);
}

void Gizmos::DrawArrow(const Vector3& position, const Vector3& direction, float size, const Vector4& color)
{
    GizmosLocal::DrawMesh(GizmoType::ARROW, GizmosLocal::s_ArrowMesh, direction, GetArrowMatrix(position, direction, size), color);
}

void Gizmos::DrawArrowCube(const Vector3& position, const Vector3& direction, float size, const Vector4& color)
{
    GizmosLocal::DrawMesh(GizmoType::ARROW_CUBE, GizmosLocal::s_ArrowCubeMesh, direction, GetArrowMatrix(position, direction, size), color);
}

void Gizmos::DrawDisk(const Vector3& position, const Vector3& normal, float radius, const Vector4& color)
{
    GizmosLocal::DrawMesh(GizmoType::DISK, GizmosLocal::s_DiskMesh, normal, GetDiskMatrix(position, normal, radius), color);
}

std::shared_ptr<DrawableGeometry> Gizmos::GetArrowGeometry()
{
    return GizmosLocal::GetGizmosGeometry(GizmoType::ARROW);
}

std::shared_ptr<DrawableGeometry> Gizmos::GetArrowCubeGeometry()
{
    return GizmosLocal::GetGizmosGeometry(GizmoType::ARROW_CUBE);
}

std::shared_ptr<DrawableGeometry> Gizmos::GetDiskGeometry()
{
    return GizmosLocal::GetGizmosGeometry(GizmoType::DISK);
}

Matrix4x4 Gizmos::GetArrowMatrix(const Vector3& position, const Vector3& direction, float size)
{
    // Arrow models look along +Z
    const Vector3 forward = direction.Normalize();
    const Vector3 right = Vector3::Cross(GizmosLocal::GetUpVector(forward), forward).Normalize();
    return GizmosLocal::GetBasisMatrix(position, right, Vector3::Cross(forward, right), forward, size);
}

Matrix4x4 Gizmos::GetDiskMatrix(const Vector3& position, const Vector3& normal, float radius)
{
    // The disk model has a radius of 1 and faces along X
    const Vector3 right = normal.Normalize();
    const Vector3 forward = Vector3::Cross(right, GizmosLocal::GetUpVector(right)).Normalize();
    return GizmosLocal::GetBasisMatrix(position, right, Vector3::Cross(forward, right), forward, radius);
}

void Gizmos::Init()
{
    // wire cube
    {
        std::vector<int> wireCubeIndices
        {
            0, 1, 0, 2, 1, 3, 2, 3, 4, 5, 4, 6, 5, 7, 6, 7, 0, 4, 1, 5, 2, 6, 3, 7
        };

        GizmosLocal::s_WireCubePrimitive = std::make_shared<Lines>(GizmosLocal::s_CubeCorners, wireCubeIndices, "WireCube");
    }

    // wire rect
    {
        std::vector<Vector3> wireRectCorners
        {
            {0, 0, 0.5f},
            {1, 0, 0.5f},
            {0, 1, 0.5f},
            {1, 1, 0.5f}
        };

        std::vector<int> wireRectIndices
        {
            0, 1, 1, 3, 3, 2, 0, 2
        };

        GizmosLocal::s_WireRectPrimitive = std::make_shared<Lines>(wireRectCorners, wireRectIndices, "WireRect");
    }

    // arrows and disk
    GizmosLocal::s_ArrowMesh = Resources::Load<Mesh>("core_resources/models/Arrow");
    GizmosLocal::s_ArrowCubeMesh = Resources::Load<Mesh>("core_resources/models/ArrowCube");
    GizmosLocal::s_DiskMesh = Resources::Load<Mesh>("core_resources/models/Disk");

    DeveloperConsole::AddCommand(L"Gizmos.Draw2D", &GizmosLocal::s_IsEnabled2D);
    DeveloperConsole::AddCommand(L"Gizmos.Draw3D", &GizmosLocal::s_IsEnabled3D);
}

const std::vector<RenderQueue::Item>& Gizmos::Get3DGizmosToDraw()
{
    return GizmosLocal::s_3DGizmosToDraw;
}

const std::vector<RenderQueue::Item>& Gizmos::Get2DGizmosToDraw()
{
    return GizmosLocal::s_2DGizmosToDraw;
}

void Gizmos::ClearGizmos()
{
    GizmosLocal::s_3DGizmosToDraw.clear();
    GizmosLocal::s_2DGizmosToDraw.clear();
}

bool Gizmos::IsEnabled2D()
{
    return GizmosLocal::s_IsEnabled2D;
}

bool Gizmos::IsEnabled3D()
{
    return GizmosLocal::s_IsEnabled3D;
}

#endif
