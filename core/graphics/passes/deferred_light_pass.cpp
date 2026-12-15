#include "deferred_light_pass.h"
#include "graphics/render_data.h"
#include "texture/texture.h"
#include "editor/profiler/profiler.h"
#include "mesh/mesh.h"
#include "types/graphics_backend_render_target_descriptor.h"
#include "types/graphics_backend_buffer_descriptor.h"
#include "resources/resources.h"
#include "graphics/graphics.h"

namespace DeferredLightPassLocal
{
	enum LightShaderVariant
	{
		RAYTRACED_REFLECTIONS = 1 << 0,
		RAYTRACED_DIFFUSE = 1 << 1,
	};
}

DeferredLightPass::DeferredLightPass(std::shared_ptr<RaytracingProbes> raytracingProbes, std::shared_ptr<RaytracingReflections> raytracingReflections, std::shared_ptr<RaytracingDiffuse> raytracingDiffuse, std::shared_ptr<ShadowCasterPass> shadowCasterPass) :
	m_ShadowCasterPass(std::move(shadowCasterPass)),
	m_RaytracingProbes(std::move(raytracingProbes)),
	m_RaytracingReflections(std::move(raytracingReflections)),
	m_RaytracingDiffuse(std::move(raytracingDiffuse))
{
	LoadShaders(false);

	m_FileWatcher.AddFile("core_resources/shaders/deferred_light.hlsl");
	m_FileWatcher.AddFile("core_resources/shaders/common/lighting.h");
	m_FileWatcher.AddFile("core_resources/shaders/raytracing/probes_sample.h");
}

void DeferredLightPass::Prepare(RenderData& renderData)
{
	Profiler::Marker marker("DeferredLightPass::Prepare");

    if (m_FileWatcher.FilesChanged())
		LoadShaders(true);

    const uint32_t width = renderData.Viewport.x;
    const uint32_t height = renderData.Viewport.y;
    if (!m_CameraColorTarget.Texture || m_CameraColorTarget.Texture->GetWidth() != width || m_CameraColorTarget.Texture->GetHeight() != height)
    {
        GraphicsBackendTextureDescriptor descriptor;
		descriptor.Type = TextureType::TEXTURE_2D;
        descriptor.Width = width;
        descriptor.Height = height;
        descriptor.Linear = true;
        descriptor.RenderTarget = true;
        descriptor.Format = TextureInternalFormat::RGBA16F;

		GraphicsBackendTextureViewDescriptor viewDescriptor{};
		viewDescriptor.Format = descriptor.Format;

        m_CameraColorTarget.Texture = std::make_shared<Texture>(descriptor, "CameraColorRT");
        m_CameraColorTarget.View = std::make_shared<TextureView>(m_CameraColorTarget.Texture, viewDescriptor, "CameraColorRT_View");
    }

    renderData.CameraColorTarget = m_CameraColorTarget;
}

void DeferredLightPass::Execute(const RenderData& renderData)
{
	Profiler::Marker marker("DeferredLightPass::Execute");

    // The reflections and diffuse passes have already run, so this binds their textures before picking the shader that reads them
    const bool hasRaytracedReflections = m_RaytracingReflections && m_RaytracingReflections->BindResources();
    const bool hasRaytracedDiffuse = m_RaytracingDiffuse && m_RaytracingDiffuse->BindResources();

    int variant = 0;
    if (hasRaytracedReflections)
        variant |= DeferredLightPassLocal::RAYTRACED_REFLECTIONS;
    if (hasRaytracedDiffuse)
        variant |= DeferredLightPassLocal::RAYTRACED_DIFFUSE;

    const std::shared_ptr<Shader> shader = m_LightShaders[variant];
    if (!shader || !shader->IsValid())
        return;

    struct
    {
        Vector2 InvTargetSize;
        Vector2 Padding;
    } constants{};

    if (!m_LightingDataBuffer)
    {
        GraphicsBackendBufferDescriptor descriptor{};
        descriptor.AllowCPUWrites = true;
        descriptor.Size = sizeof(constants);

        m_LightingDataBuffer = std::make_shared<GraphicsBuffer>(descriptor, "DeferredLight/Data");
    }
    
	constants.InvTargetSize = Vector2(1.0f / renderData.CameraColorTarget.Texture->GetWidth(), 1.0f / renderData.CameraColorTarget.Texture->GetHeight());
    m_LightingDataBuffer->SetData(&constants, 0, sizeof(constants));

    const GraphicsBackendRenderTargetDescriptor colorDescriptor{ .Attachment = FramebufferAttachment::COLOR_ATTACHMENT0, .Texture = renderData.CameraColorTarget.Texture->GetBackendTexture(), .LoadAction = LoadAction::CLEAR };

    GraphicsBackend::Current()->AttachRenderTarget(colorDescriptor);
    GraphicsBackend::Current()->AttachRenderTarget(GraphicsBackendRenderTargetDescriptor::EmptyDepth());

    Graphics::SetCameraData(renderData.ViewMatrix, renderData.ProjectionMatrix, renderData.NearPlane, renderData.FarPlane);

    GraphicsBackend::Current()->BeginRenderPass("Deferred Light Pass");
	{
		Profiler::GPUMarker gpuMarker("DeferredLightPass::Render", GPUQueue::RENDER);

        GraphicsBackend::Current()->SetDepthState(GraphicsBackendDepthDescriptor::Disabled());

        for (int i = 0; i < 2; i++)
	        GraphicsBackend::Current()->BindTexture(renderData.GBuffers[i].View->GetBackendTextureView(), i);
        GraphicsBackend::Current()->BindTexture(renderData.CameraDepthTarget.View->GetBackendTextureView(), 2);
		GraphicsBackend::Current()->BindConstantBuffer(m_LightingDataBuffer->GetBackendBuffer(), 1, 0, sizeof(constants));

        if (m_RaytracingProbes)
			m_RaytracingProbes->BindResources();
        if (m_ShadowCasterPass)
            m_ShadowCasterPass->BindShadowMaps();

		const std::shared_ptr<Mesh> fullscreenMesh = Mesh::GetFullscreenMesh();
        GraphicsBackend::Current()->UseProgram(shader->GetProgram(fullscreenMesh));
        GraphicsBackend::Current()->DrawElements(fullscreenMesh->GetGraphicsBackendGeometry(), fullscreenMesh->GetPrimitiveType(), fullscreenMesh->GetElementsCount(), fullscreenMesh->GetIndicesDataType());
	}
	GraphicsBackend::Current()->EndRenderPass();
}

void DeferredLightPass::LoadShaders(bool reload)
{
    for (int variant = 0; variant < 4; ++variant)
    {
        std::vector<std::string> defines = { "_REFLECTION", "_RECEIVE_SHADOWS", "DEFERRED_LIGHTING" };
        if (variant & DeferredLightPassLocal::RAYTRACED_REFLECTIONS)
            defines.emplace_back("RAYTRACED_REFLECTIONS");
        if (variant & DeferredLightPassLocal::RAYTRACED_DIFFUSE)
            defines.emplace_back("RAYTRACED_DIFFUSE");

        m_LightShaders[variant] = Resources::LoadShader("core_resources/shaders/deferred_light", defines, reload);
    }
}
