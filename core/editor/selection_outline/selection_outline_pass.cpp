#if RENDER_ENGINE_EDITOR

#include "selection_outline_pass.h"
#include "material/material.h"
#include "shader/shader.h"
#include "editor/hierarchy.h"
#include "texture/texture.h"
#include "graphics_backend_api.h"
#include "graphics_backend_debug_group.h"
#include "renderer/renderer.h"
#include "gameObject/gameObject.h"
#include "enums/framebuffer_attachment.h"
#include "enums/load_action.h"
#include "types/graphics_backend_render_target_descriptor.h"
#include "editor/profiler/profiler.h"
#include "vector2/vector2.h"
#include "graphics_buffer/graphics_buffer.h"
#include "mesh/mesh.h"
#include "graphics/render_data.h"
#include "graphics/render_settings/render_settings.h"
#include "types/graphics_backend_buffer_descriptor.h"
#include "resources/resources.h"

void CheckTexture(TextureResources& textureResources, uint32_t width, uint32_t height)
{
    if (!textureResources.Texture || textureResources.Texture->GetWidth() != width || textureResources.Texture->GetHeight() != height)
    {
        GraphicsBackendTextureDescriptor descriptor;
		descriptor.Type = TextureType::TEXTURE_2D;
        descriptor.Width = width;
        descriptor.Height = height;
        descriptor.RenderTarget = true;
        descriptor.Linear = true;
        descriptor.Format = TextureInternalFormat::R16F;

        textureResources.Texture = std::make_shared<Texture>(descriptor, "SilhouetteRT");
        textureResources.Texture->SetWrapMode(TextureWrapMode::CLAMP_TO_EDGE);
        textureResources.Texture->SetFilteringMode(TextureFilteringMode::NEAREST);

		GraphicsBackendTextureViewDescriptor viewDescriptor{};
		viewDescriptor.Format = descriptor.Format;

		textureResources.View = std::make_shared<TextureView>(textureResources.Texture, viewDescriptor, "SilhouetteRT_View");
    }
}

SelectionOutlinePass::SelectionOutlinePass() :
    RenderPass()
{
    m_SilhouetteMaterial = std::make_shared<Material>(Resources::LoadShader("core_resources/shaders/silhouette", {}), "Silhouette");
    m_SilhouetteMaterial->DepthDescriptor = GraphicsBackendDepthDescriptor::AlwaysPassNoWrite();
}

void SelectionOutlinePass::Prepare(RenderData& renderData)
{
    static std::vector<std::shared_ptr<Renderer>> selectedRenderers;

    Profiler::Marker marker("SelectionOutlinePass::Prepare");

    const std::unordered_set<std::shared_ptr<GameObject>>& selectedGameObjects = Hierarchy::GetSelectedGameObjects();
    if (selectedGameObjects.empty())
    {
        m_SelectedObjectsQueue.Clear();
        return;
    }

    selectedRenderers.clear();
    selectedRenderers.reserve(selectedGameObjects.size());

    for (const std::shared_ptr<GameObject>& go : selectedGameObjects)
    {
        if (go && go->GetRenderer() && go->IsActiveInHierarchy())
            selectedRenderers.push_back(go->GetRenderer());
    }

    RenderSettings settings{};
    settings.OverrideMaterial = m_SilhouetteMaterial;

    const Matrix4x4 vpMatrix = renderData.ProjectionMatrix * renderData.ViewMatrix;
    m_SelectedObjectsQueue.Prepare(vpMatrix, selectedRenderers, settings);
}

void SelectionOutlinePass::Execute(const RenderData& renderData)
{
    static TextureResources silhouetteRenderTarget{};
    static Vector4 outlineColor {1, 0.73f, 0, 1};

    Profiler::Marker marker("SelectionOutlinePass::Execute");

    if (m_SelectedObjectsQueue.IsEmpty())
        return;

    CheckTexture(silhouetteRenderTarget, renderData.Viewport.x, renderData.Viewport.y);

    GraphicsBackend::Current()->AttachRenderTarget(GraphicsBackendRenderTargetDescriptor::EmptyDepth());

    // render selected gameObjects
    {
        const GraphicsBackendRenderTargetDescriptor colorTarget{ FramebufferAttachment::COLOR_ATTACHMENT0, silhouetteRenderTarget.Texture->GetBackendTexture(), LoadAction::CLEAR, StoreAction::STORE };
        GraphicsBackend::Current()->AttachRenderTarget(colorTarget);

        GraphicsBackend::Current()->BeginRenderPass("Selection Outline Pass");
        {
            Profiler::GPUMarker gpuMarker("Selection Outline Pass");

            // The silhouette shader marks the parts that other objects cover
            GraphicsBackend::Current()->BindTexture(renderData.CameraDepthTarget.View->GetBackendTextureView(), 0);
            m_SelectedObjectsQueue.Draw();
        }
        GraphicsBackend::Current()->EndRenderPass();
    }

    // blit to screen
    {
        struct OutlineData
        {
            Vector4 Color;

            Vector2 InvTextureSize;
            Vector2 Padding0;
        };

        GraphicsBackendBufferDescriptor bufferDescriptor{};
        bufferDescriptor.AllowCPUWrites = true;
        bufferDescriptor.Size = sizeof(OutlineData);

        static std::shared_ptr<Shader> blitShader = Resources::LoadShader("core_resources/shaders/outlineBlit", {});
        static std::shared_ptr<GraphicsBuffer> blitDataBuffer = std::make_shared<GraphicsBuffer>(bufferDescriptor, "Selection Outline Data");

        if (!blitShader || !blitShader->IsValid())
			return;

        OutlineData data{};
        data.Color = outlineColor;
        data.InvTextureSize = Vector2(1.0f / silhouetteRenderTarget.Texture->GetWidth(), 1.0f / silhouetteRenderTarget.Texture->GetHeight());

        const std::shared_ptr<Mesh> fullscreenMesh = Mesh::GetFullscreenMesh();

        const GraphicsBackendRenderTargetDescriptor colorTarget{ FramebufferAttachment::COLOR_ATTACHMENT0, renderData.PostProcessedTarget.Texture->GetBackendTexture(), LoadAction::LOAD, StoreAction::STORE };
        GraphicsBackend::Current()->AttachRenderTarget(colorTarget);

        GraphicsBackend::Current()->BeginRenderPass("Selection Blit Pass");
        {
            Profiler::GPUMarker gpuMarker("Selection Blit Pass");

            blitDataBuffer->SetData(&data, 0, sizeof(data));
            GraphicsBackend::Current()->BindConstantBuffer(blitDataBuffer->GetBackendBuffer(), 0, 0, sizeof(data));
            GraphicsBackend::Current()->BindTextureSampler(silhouetteRenderTarget.View->GetBackendTextureView(), silhouetteRenderTarget.Texture->GetBackendSampler(), 0);

            GraphicsBackend::Current()->SetDepthState(GraphicsBackendDepthDescriptor::AlwaysPassNoWrite());

            GraphicsBackend::Current()->UseProgram(blitShader->GetProgram(fullscreenMesh));
            GraphicsBackend::Current()->DrawElements(fullscreenMesh->GetGraphicsBackendGeometry(), fullscreenMesh->GetPrimitiveType(), fullscreenMesh->GetElementsCount(), fullscreenMesh->GetIndicesDataType());
        }
        GraphicsBackend::Current()->EndRenderPass();
    }
}

#endif
