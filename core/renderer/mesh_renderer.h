#ifndef RENDER_ENGINE_MESH_RENDERER_H
#define RENDER_ENGINE_MESH_RENDERER_H

#include "renderer.h"
#include <memory>

class Mesh;

class MeshRenderer: public Renderer
{
public:
    DECLARE_COMPONENT_CONSTRUCTORS(MeshRenderer)

    MeshRenderer(std::shared_ptr<Mesh>              _mesh,
                 const std::shared_ptr<Material>    &_material);
    ~MeshRenderer() override = default;

    Bounds GetAABB() const override;
    std::shared_ptr<DrawableGeometry> GetGeometry() override;
    void SetMesh(const std::shared_ptr<Mesh>& mesh);

#if RENDER_ENGINE_EDITOR
    void DrawInspector(InspectorFields& fields) override;
#endif

    MeshRenderer(const MeshRenderer &) = delete;
    MeshRenderer(MeshRenderer &&)      = delete;

    MeshRenderer &operator=(const MeshRenderer &) = delete;
    MeshRenderer &operator=(MeshRenderer &&) = delete;

private:
    MeshRenderer() = default;

    std::shared_ptr<Mesh> m_Mesh;
    // Paths the mesh and the material were loaded from. Empty if they weren't loaded from files
    std::string m_MeshPath;
    std::string m_MaterialPath;
    std::shared_mutex m_MeshMutex;
};

#endif //RENDER_ENGINE_MESH_RENDERER_H
