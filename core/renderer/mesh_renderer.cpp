#include "mesh_renderer.h"
#include "material/material.h"
#include "mesh/mesh.h"
#include "shader/shader.h"
#include "resources/resources.h"
#include "editor/inspector_fields.h"

std::shared_ptr<MeshRenderer> MeshRenderer::Create(const nlohmann::json& componentData)
{
    std::shared_ptr<MeshRenderer> renderer = std::shared_ptr<MeshRenderer>(new MeshRenderer());

    componentData.at("Mesh").get_to(renderer->m_MeshPath);
    renderer->SetMesh(Resources::Load<Mesh>(renderer->m_MeshPath));

    componentData.at("Material").get_to(renderer->m_MaterialPath);
    renderer->SetMaterial(Resources::Load<Material>(renderer->m_MaterialPath));

    if (componentData.contains("CastShadows"))
        componentData.at("CastShadows").get_to(renderer->CastShadows);

    if (componentData.contains("StencilValue"))
        componentData.at("StencilValue").get_to(renderer->StencilValue);

    return renderer;
}

std::shared_ptr<Worker::Task> MeshRenderer::CreateAsync(const nlohmann::json& componentData, const std::function<void(std::shared_ptr<MeshRenderer>)>& callback)
{
    std::shared_ptr<MeshRenderer> renderer = std::shared_ptr<MeshRenderer>(new MeshRenderer());
    std::shared_ptr<Worker::Task> task = Worker::CreateTask([callback, renderer](){callback(renderer);}, Worker::Priority::LOADING);

    componentData.at("Mesh").get_to(renderer->m_MeshPath);
    std::shared_ptr<Worker::Task> meshTask = Resources::LoadAsync<Mesh>(renderer->m_MeshPath, [renderer](std::shared_ptr<Mesh> mesh)
                                                                        { renderer->SetMesh(mesh); });

    componentData.at("Material").get_to(renderer->m_MaterialPath);
    std::shared_ptr<Worker::Task> materialTask = Resources::LoadAsync<Material>(renderer->m_MaterialPath, [renderer](std::shared_ptr<Material> material)
                                                                                { renderer->SetMaterial(material); });

    task->AddDependency(meshTask);
    task->AddDependency(materialTask);
    task->Schedule();

    if (componentData.contains("CastShadows"))
        componentData.at("CastShadows").get_to(renderer->CastShadows);

    if (componentData.contains("StencilValue"))
        componentData.at("StencilValue").get_to(renderer->StencilValue);

    return task;
}

MeshRenderer::MeshRenderer(std::shared_ptr<Mesh>              _mesh,
                           const std::shared_ptr<Material>   &_material) :
    Renderer(_material),
    m_Mesh(std::move(_mesh))
{
}

Bounds MeshRenderer::GetAABB() const
{
    return m_Mesh ? GetModelMatrix() * m_Mesh->GetBounds() : Bounds();
}

std::shared_ptr<DrawableGeometry> MeshRenderer::GetGeometry()
{
    std::shared_lock lock(m_MeshMutex);
    return m_Mesh;
}

#if RENDER_ENGINE_EDITOR
void MeshRenderer::DrawInspector(InspectorFields& fields)
{
    // Changing the assets would need a reload, so their paths are only shown
    fields.DrawReadOnlyText("Mesh", m_MeshPath);
    fields.DrawReadOnlyText("Material", m_MaterialPath);

    fields.DrawBool("Cast Shadows", CastShadows);

    int stencilValue = StencilValue;
    if (fields.DrawInt("Stencil Value", stencilValue, 0, 255))
        StencilValue = static_cast<uint8_t>(stencilValue);
}
#endif

void MeshRenderer::SetMesh(const std::shared_ptr<Mesh> &mesh)
{
    std::unique_lock lock(m_MeshMutex);
    m_Mesh = mesh;
}