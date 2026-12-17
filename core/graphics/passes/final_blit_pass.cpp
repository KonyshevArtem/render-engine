#include "final_blit_pass.h"
#include "editor/profiler/profiler.h"
#include "enums/resource_state.h"
#include "graphics/render_data.h"
#include "texture/texture.h"
#include "material/material.h"
#include "shader/shader.h"
#include "types/graphics_backend_render_target_descriptor.h"
#include "graphics_buffer/graphics_buffer.h"
#include "mesh/mesh.h"
#include "resources/resources.h"
#include "enums/gpu_queue.h"

FinalBlitPass::FinalBlitPass(bool renderToTexture) :
    RenderPass(),
    m_RenderToTexture(renderToTexture)
{
    m_BlitShader = Resources::LoadShader("core_resources/shaders/blit", {});
}

void FinalBlitPass::SetRenderToTexture(bool renderToTexture)
{
    m_RenderToTexture = renderToTexture;
}

void FinalBlitPass::Prepare(RenderData& renderData)
{
    if (!m_RenderToTexture)
    {
        m_Target.Clear();
        return;
    }

    const uint32_t width = static_cast<uint32_t>(renderData.Viewport.x);
    const uint32_t height = static_cast<uint32_t>(renderData.Viewport.y);
    if (m_Target.Texture && m_Target.Texture->GetWidth() == width && m_Target.Texture->GetHeight() == height)
        return;

    GraphicsBackendTextureDescriptor descriptor;
    descriptor.Type = TextureType::TEXTURE_2D;
    descriptor.Format = TextureInternalFormat::RGBA8;
    descriptor.Width = width;
    descriptor.Height = height;
    descriptor.Linear = true;
    descriptor.RenderTarget = true;

    GraphicsBackendTextureViewDescriptor viewDescriptor{};
    viewDescriptor.Format = descriptor.Format;

    m_Target.Texture = std::make_shared<Texture>(descriptor, "FinalBlitRT");
    m_Target.View = std::make_shared<TextureView>(m_Target.Texture, viewDescriptor, "FinalBlitRT_View");
}

void FinalBlitPass::Execute(const RenderData& renderData)
{
    Profiler::Marker marker("FinalBlitPass::Execute");

    if (!m_BlitShader || !m_BlitShader->IsValid())
		return;

    const bool renderToTexture = m_RenderToTexture && m_Target.Texture;

    GraphicsBackendRenderTargetDescriptor colorTargetDesc = GraphicsBackendRenderTargetDescriptor::ColorBackbuffer();
    if (renderToTexture)
    {
        colorTargetDesc = {};
        colorTargetDesc.Attachment = FramebufferAttachment::COLOR_ATTACHMENT0;
        colorTargetDesc.Texture = m_Target.Texture->GetBackendTexture();
        colorTargetDesc.LoadAction = LoadAction::DONT_CARE;
    }

    GraphicsBackend::Current()->AttachRenderTarget(colorTargetDesc);
    GraphicsBackend::Current()->AttachRenderTarget(GraphicsBackendRenderTargetDescriptor::EmptyDepth());

    GraphicsBackend::Current()->BeginRenderPass("Final Blit Pass");
    {
        Profiler::GPUMarker gpuMarker("FinalBlitPass::Execute");

        GraphicsBackend::Current()->BindTextureSampler(renderData.PostProcessedTarget.View->GetBackendTextureView(), renderData.PostProcessedTarget.Texture->GetBackendSampler(), 0);
        GraphicsBackend::Current()->SetDepthState(GraphicsBackendDepthDescriptor::Disabled());

        const std::shared_ptr<Mesh> fullscreenMesh = Mesh::GetFullscreenMesh();
        GraphicsBackend::Current()->UseProgram(m_BlitShader->GetProgram(fullscreenMesh));
        GraphicsBackend::Current()->DrawElements(fullscreenMesh->GetGraphicsBackendGeometry(), fullscreenMesh->GetPrimitiveType(), fullscreenMesh->GetElementsCount(), fullscreenMesh->GetIndicesDataType());
    }
    GraphicsBackend::Current()->EndRenderPass();

    // The target is sampled outside of the engine's resource tracking (e.g. by ImGui), so leave it readable
    if (renderToTexture)
        GraphicsBackend::Current()->TransitionTexture(m_Target.Texture->GetBackendTexture(), ResourceState::ALL_SHADER_RESOURCE, GPUQueue::RENDER);
}
