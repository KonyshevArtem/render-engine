#include "raytracing_pass.h"
#include "shader/shader.h"
#include "developer_console/developer_console.h"
#include "graphics_backend_api.h"
#include "raytracing_scene.h"
#include "editor/profiler/profiler.h"
#include "enums/resource_state.h"
#include "graphics/render_data.h"
#include "texture/texture.h"
#include "graphics_buffer/graphics_buffer.h"
#include "types/graphics_backend_buffer_descriptor.h"
#include "mesh/mesh.h"
#include "types/graphics_backend_render_target_descriptor.h"
#include "global_constants.h"
#include "editor/texture_viewer/texture_viewer.h"
#include "graphics/graphics_settings.h"
#include "resources/resources.h"
#include "graphics/graphics.h"
#include "graphics_buffer/ring_buffer.h"

#include <algorithm>

namespace RaytracingPassLocal
{
	// One temporal dispatch plus the spatial iterations, each needs its own constant buffer slice
	constexpr int k_MaxShadowsDenoiseSpatialIterations = 5;

	void UpdateRWTextureResources(TextureResources& textureResources, uint32_t width, uint32_t height, TextureInternalFormat format, const std::string& name, bool& outRecreated)
	{
		if (textureResources.Texture && textureResources.Texture->GetWidth() == width && textureResources.Texture->GetHeight() == height)
			return;

		GraphicsBackendTextureDescriptor descriptor{};
		descriptor.Type = TextureType::TEXTURE_2D;
		descriptor.Width = width;
		descriptor.Height = height;
		descriptor.MipLevels = 1;
		descriptor.Format = format;
		descriptor.Linear = true;
		descriptor.ReadWrite = true;

		GraphicsBackendTextureViewDescriptor viewDescriptor{};
		viewDescriptor.Format = format;

		textureResources.Texture = std::make_shared<Texture>(descriptor, name);
		textureResources.View = std::make_shared<TextureView>(textureResources.Texture, viewDescriptor, name + "_View");

		viewDescriptor.ReadWrite = true;
		textureResources.RWView = std::make_shared<TextureView>(textureResources.Texture, viewDescriptor, name + "_RWView");

		outRecreated = true;
	}
}

RaytracingPass::RaytracingPass(const std::shared_ptr<RaytracingScene>& rtScene) :
	m_PrimaryRaysDebugEnabled(false),
	m_PrimaryRaysDebugInstancesEnabled(false),
	m_PrimaryRaysDebugUVEnabled(false),
	m_RaytracedShadowsEnabled(true),
	m_RaytracedSoftShadowsEnabled(true),
	m_ShadowsHistoryIndex(0),
	m_ShadowsHistoryValid(false),
	m_ShadowsDenoiseEnabled(true),
	m_RaytracingScene(rtScene),
	m_Rng(std::random_device{}())
{
	LoadShaders(false);
	m_FileWatcher.AddFile("core_resources/shaders/raytracing/primary_rays_debug.hlsl");
	m_FileWatcher.AddFile("core_resources/shaders/raytracing/raytraced_shadows.hlsl");
	m_FileWatcher.AddFile("core_resources/shaders/raytracing/raytracing_shadows.h");
	m_FileWatcher.AddFile("core_resources/shaders/raytracing/raytracing_common.h");
	m_FileWatcher.AddFile("core_resources/shaders/raytracing/raytraced_shadows_denoise_common.h");
	m_FileWatcher.AddFile("core_resources/shaders/raytracing/raytracing_denoise_common.h");
	m_FileWatcher.AddFile("core_resources/shaders/raytracing/raytraced_shadows_denoise_temporal.hlsl");
	m_FileWatcher.AddFile("core_resources/shaders/raytracing/raytraced_shadows_denoise_spatial.hlsl");

	DeveloperConsole::AddCommand(L"Raytracing.Debug.PrimaryRays", &m_PrimaryRaysDebugEnabled);
	DeveloperConsole::AddCommand(L"Raytracing.Debug.PrimaryRays.Instances", &m_PrimaryRaysDebugInstancesEnabled);
	DeveloperConsole::AddCommand(L"Raytracing.Debug.PrimaryRays.UV", &m_PrimaryRaysDebugUVEnabled);
	DeveloperConsole::AddCommand(L"Raytracing.Shadows.Enabled", &m_RaytracedShadowsEnabled);
	DeveloperConsole::AddCommand(L"Raytracing.Shadows.Soft", &m_RaytracedSoftShadowsEnabled);
	DeveloperConsole::AddCommand(L"Raytracing.Shadows.Samples", &m_RaytracedShadowsSamplesCount);
	DeveloperConsole::AddCommand(L"Raytracing.Shadows.Denoise", &m_ShadowsDenoiseEnabled);
	DeveloperConsole::AddCommand(L"Raytracing.Shadows.Denoise.SpatialIterations", &m_ShadowsDenoiseSpatialIterations);
	DeveloperConsole::AddCommand(L"Raytracing.Shadows.Denoise.MaxHistory", &m_ShadowsDenoiseMaxHistory);

	GraphicsBackendBufferDescriptor denoiseBufferDescriptor{};
	denoiseBufferDescriptor.Size = 256 * (1 + RaytracingPassLocal::k_MaxShadowsDenoiseSpatialIterations);
	denoiseBufferDescriptor.AllowCPUWrites = true;
	m_ShadowsDenoiseDataBuffer = std::make_shared<RingBuffer>(denoiseBufferDescriptor, "Raytracing/ShadowsDenoiseData");

	m_BlueNoiseTexture.Texture = Resources::Load<Texture>("core_resources/textures/noise/blue_noise");

	GraphicsBackendTextureViewDescriptor noiseTextureViewDescriptor{};
	noiseTextureViewDescriptor.Format = m_BlueNoiseTexture.Texture->GetTextureDescriptor().Format;
	m_BlueNoiseTexture.View = std::make_shared<TextureView>(m_BlueNoiseTexture.Texture, noiseTextureViewDescriptor, "Raytracing/BlueNoiseTextureView");
}

void RaytracingPass::Prepare(RenderData& renderData)
{
	if (m_FileWatcher.FilesChanged())
		LoadShaders(true);

	renderData.RaytracedShadowsEnabled = m_RaytracedShadowsEnabled;
	if (m_RaytracedShadowsEnabled)
	{
		Shader::AddGlobalDefine("_RAYTRACED_SHADOWS");

		const uint32_t width = renderData.CameraDepthTarget.Texture->GetWidth();
		const uint32_t height = renderData.CameraDepthTarget.Texture->GetHeight();
		if (!m_RaytracedShadowsTarget.Texture || m_RaytracedShadowsTarget.Texture->GetWidth() != width || m_RaytracedShadowsTarget.Texture->GetHeight() != height)
		{
			GraphicsBackendTextureDescriptor textureDescriptor{};
			textureDescriptor.Type = TextureType::TEXTURE_2D;
			textureDescriptor.Width = width;
			textureDescriptor.Height = height;
			textureDescriptor.MipLevels = 1;
			textureDescriptor.Format = TextureInternalFormat::R16F;
			textureDescriptor.Linear = true;
			textureDescriptor.RenderTarget = true;

			GraphicsBackendTextureViewDescriptor textureViewDescriptor{};
			textureViewDescriptor.Format = textureDescriptor.Format;

			m_RaytracedShadowsTarget.Texture = std::make_shared<Texture>(textureDescriptor, "Raytracing/RaytracedShadowsTarget");
			m_RaytracedShadowsTarget.View = std::make_shared<TextureView>(m_RaytracedShadowsTarget.Texture, textureViewDescriptor, "Raytracing/RaytracedShadowsTargetView");
		}

		renderData.RaytracedShadowsTarget = m_RaytracedShadowsTarget;

		if (m_ShadowsDenoiseEnabled)
			UpdateShadowsDenoiseTextures(width, height);
		else
			ClearShadowsDenoiseTextures();
	}
	else
	{
		Shader::RemoveGlobalDefine("_RAYTRACED_SHADOWS");
		ClearShadowsDenoiseTextures();
	}
}

void RaytracingPass::Execute(const RenderData& renderData)
{
}

void RaytracingPass::ExecuteRaytracedShadows(const RenderData& renderData)
{
	if (!m_RaytracedShadowsEnabled)
		return;

	const std::shared_ptr<Shader> shader = m_RaytracedShadowsShaders[m_RaytracedSoftShadowsEnabled ? 1 : 0];
	if (!shader || !shader->IsValid())
	{
		// The shadow mask slot can still hold a denoise texture that Prepare destroyed (resize, denoise turned off)
		GraphicsBackend::Current()->BindTexture(renderData.RaytracedShadowsTarget.View->GetBackendTextureView(), GlobalConstants::TextureIndex::RT_SHADOW_MASK);
		m_ShadowsHistoryValid = false;
		return;
	}

	Profiler::Marker _("RaytracingPass::ExecuteRaytracedShadows");

	GraphicsBackendRenderTargetDescriptor colorTargetDescriptor{};
	colorTargetDescriptor.Texture = renderData.RaytracedShadowsTarget.Texture->GetBackendTexture();
	colorTargetDescriptor.Attachment = FramebufferAttachment::COLOR_ATTACHMENT0;
	colorTargetDescriptor.LoadAction = LoadAction::CLEAR;

	GraphicsBackend::Current()->AttachRenderTarget(colorTargetDescriptor);
	GraphicsBackend::Current()->AttachRenderTarget(GraphicsBackendRenderTargetDescriptor::EmptyDepth());

	GraphicsBackend::Current()->BeginRenderPass("RaytracingPass::ExecuteRaytracedShadows");
	{
		Profiler::GPUMarker gpuMarker("RaytracingPass::ExecuteRaytracedShadows");

		struct
		{
			Vector2 InvTargetSize;
			float ShadowsDistance;
			uint32_t SamplesCount;

			Vector2 Random;
			Vector2 Padding0;
		} constants;

		std::uniform_real_distribution<float> dist(0.0f, 1.0f);

		constants.InvTargetSize = Vector2(1.0f / renderData.RaytracedShadowsTarget.Texture->GetWidth(), 1.0f / renderData.RaytracedShadowsTarget.Texture->GetHeight());
		constants.ShadowsDistance = GraphicsSettings::GetShadowDistance();
		constants.SamplesCount = m_RaytracedShadowsSamplesCount;
		constants.Random = Vector2(dist(m_Rng), dist(m_Rng));

		if (!m_RaytracedShadowsDataBuffer)
		{
			GraphicsBackendBufferDescriptor bufferDescriptor{};
			bufferDescriptor.Size = sizeof(constants);
			bufferDescriptor.AllowCPUWrites = true;
			m_RaytracedShadowsDataBuffer = std::make_shared<GraphicsBuffer>(bufferDescriptor, "Raytracing/PrimaryRaysDebugBuffer", nullptr);
		}

		m_RaytracedShadowsDataBuffer->SetData(&constants, 0, sizeof(constants));

		GraphicsBackend::Current()->SetDepthState(GraphicsBackendDepthDescriptor::Disabled());
		GraphicsBackend::Current()->SetBlendState(GraphicsBackendBlendDescriptor{});

		m_RaytracingScene->BindResources();

		GraphicsBackend::Current()->BindTexture(renderData.CameraDepthTarget.View->GetBackendTextureView(), 0);
		GraphicsBackend::Current()->BindTexture(renderData.GBuffers[1].View->GetBackendTextureView(), 1);
		GraphicsBackend::Current()->BindTextureSampler(m_BlueNoiseTexture.View->GetBackendTextureView(), m_BlueNoiseTexture.Texture->GetBackendSampler(), 2);
		GraphicsBackend::Current()->BindConstantBuffer(m_RaytracedShadowsDataBuffer->GetBackendBuffer(), 0, 0, sizeof(constants));

		const std::shared_ptr<Mesh> fullscreenMesh = Mesh::GetFullscreenMesh();
		GraphicsBackend::Current()->UseProgram(shader->GetProgram(fullscreenMesh));
		GraphicsBackend::Current()->DrawElements(fullscreenMesh->GetGraphicsBackendGeometry(), fullscreenMesh->GetPrimitiveType(), fullscreenMesh->GetElementsCount(), fullscreenMesh->GetIndicesDataType());
	}
	GraphicsBackend::Current()->EndRenderPass();

	TextureViewer::RegisterTexture(renderData.RaytracedShadowsTarget.View, "Raytracing/Shadows");

	std::shared_ptr<TextureView> shadowMask = m_ShadowsDenoiseEnabled ? ExecuteShadowsDenoise(renderData) : nullptr;
	if (!shadowMask)
	{
		shadowMask = renderData.RaytracedShadowsTarget.View;
		m_ShadowsHistoryValid = false;
	}

	GraphicsBackend::Current()->BindTexture(shadowMask->GetBackendTextureView(), GlobalConstants::TextureIndex::RT_SHADOW_MASK);
}

std::shared_ptr<TextureView> RaytracingPass::ExecuteShadowsDenoise(const RenderData& renderData)
{
	if (!m_ShadowsHistory[0].Texture)
		return nullptr;
	if (!m_ShadowsDenoiseTemporalShader || !m_ShadowsDenoiseTemporalShader->IsValid() || !m_ShadowsDenoiseSpatialShader || !m_ShadowsDenoiseSpatialShader->IsValid())
		return nullptr;

	Profiler::Marker _("RaytracingPass::ExecuteShadowsDenoise");

	const uint32_t width = renderData.RaytracedShadowsTarget.Texture->GetWidth();
	const uint32_t height = renderData.RaytracedShadowsTarget.Texture->GetHeight();

	const uint32_t prevHistoryIndex = m_ShadowsHistoryIndex;
	const uint32_t historyIndex = 1 - prevHistoryIndex;
	const Matrix4x4 viewProjMatrix = Graphics::GetGPUProjectionMatrix(renderData.ProjectionMatrix) * renderData.ViewMatrix;
	// Same as _InvVPMatrix in the camera data: takes depth in [0, 1]
	Matrix4x4 depthRemap = Matrix4x4::Identity();
	depthRemap.m22 = 2.0f;
	depthRemap.m32 = -1.0f;
	const Matrix4x4 invViewProjMatrix = (renderData.ProjectionMatrix * renderData.ViewMatrix).Invert() * depthRemap;
	const int spatialIterations = std::clamp(m_ShadowsDenoiseSpatialIterations, 0, RaytracingPassLocal::k_MaxShadowsDenoiseSpatialIterations);

	uint32_t outputIndex = 0;

	GraphicsBackend::Current()->BeginComputePass("RaytracingPass::ExecuteShadowsDenoise");
	{
		Profiler::GPUMarker gpuMarker("RaytracingPass::ExecuteShadowsDenoise");

		Graphics::SetCameraData(renderData.ViewMatrix, renderData.ProjectionMatrix, renderData.NearPlane, renderData.FarPlane);

		// Temporal accumulation
		{
			struct
			{
				Matrix4x4 PrevVPMatrix;
				Matrix4x4 PrevInvVPMatrix;

				Vector2UI TargetSize;
				Vector2 InvTargetSize;

				float MaxHistoryLength;
				uint32_t ResetHistory;
				Vector2 Padding0;
			} temporalData{};

			temporalData.PrevVPMatrix = m_PrevViewProjMatrix;
			temporalData.PrevInvVPMatrix = m_PrevInvViewProjMatrix;
			temporalData.TargetSize = Vector2UI(width, height);
			temporalData.InvTargetSize = Vector2(1.0f / width, 1.0f / height);
			temporalData.MaxHistoryLength = static_cast<float>(std::max(m_ShadowsDenoiseMaxHistory, 1));
			temporalData.ResetHistory = m_ShadowsHistoryValid ? 0 : 1;

			const uint64_t offset = m_ShadowsDenoiseDataBuffer->SetData(&temporalData, 0, sizeof(temporalData));
			GraphicsBackend::Current()->BindConstantBuffer(m_ShadowsDenoiseDataBuffer->GetBackendBuffer(), 0, offset, sizeof(temporalData));

			GraphicsBackend::Current()->BindTexture(renderData.RaytracedShadowsTarget.View->GetBackendTextureView(), 0);
			GraphicsBackend::Current()->BindTexture(renderData.CameraDepthTarget.View->GetBackendTextureView(), 1);
			GraphicsBackend::Current()->BindTexture(m_ShadowsHistory[prevHistoryIndex].View->GetBackendTextureView(), 2);
			GraphicsBackend::Current()->BindTexture(renderData.PrevCameraDepthTarget.View->GetBackendTextureView(), 3);
			GraphicsBackend::Current()->BindRWTexture(m_ShadowsHistory[historyIndex].RWView->GetBackendTextureView(), 0);
			GraphicsBackend::Current()->BindRWTexture(m_ShadowsDenoised[outputIndex].RWView->GetBackendTextureView(), 1);

			GraphicsBackend::Current()->UseProgram(m_ShadowsDenoiseTemporalShader->GetProgram());
			GraphicsBackend::Current()->Dispatch(width, height, 1);
		}

		// Spatial filter, the tap spacing doubles every iteration
		for (int i = 0; i < spatialIterations; ++i)
		{
			struct
			{
				Vector2UI TargetSize;
				int32_t StepSize;
				float Padding0;

				Vector2 InvTargetSize;
				Vector2 Padding1;
			} spatialData{};

			spatialData.TargetSize = Vector2UI(width, height);
			spatialData.InvTargetSize = Vector2(1.0f / width, 1.0f / height);
			spatialData.StepSize = 1 << i;

			const uint64_t offset = m_ShadowsDenoiseDataBuffer->SetData(&spatialData, 0, sizeof(spatialData));
			GraphicsBackend::Current()->BindConstantBuffer(m_ShadowsDenoiseDataBuffer->GetBackendBuffer(), 0, offset, sizeof(spatialData));

			const uint32_t inputIndex = outputIndex;
			outputIndex = 1 - outputIndex;

			GraphicsBackend::Current()->BindTexture(m_ShadowsDenoised[inputIndex].View->GetBackendTextureView(), 0);
			GraphicsBackend::Current()->BindTexture(renderData.CameraDepthTarget.View->GetBackendTextureView(), 1);
			GraphicsBackend::Current()->BindTexture(renderData.GBuffers[1].View->GetBackendTextureView(), 2);
			GraphicsBackend::Current()->BindRWTexture(m_ShadowsDenoised[outputIndex].RWView->GetBackendTextureView(), 0);

			GraphicsBackend::Current()->UseProgram(m_ShadowsDenoiseSpatialShader->GetProgram());
			GraphicsBackend::Current()->Dispatch(width, height, 1);
		}
	}
	GraphicsBackend::Current()->EndComputePass();

	m_PrevViewProjMatrix = viewProjMatrix;
	m_PrevInvViewProjMatrix = invViewProjMatrix;
	m_ShadowsHistoryIndex = historyIndex;
	m_ShadowsHistoryValid = true;

	TextureViewer::RegisterTexture(m_ShadowsHistory[historyIndex].View, "Raytracing/ShadowsHistory");
	TextureViewer::RegisterTexture(m_ShadowsDenoised[outputIndex].View, "Raytracing/ShadowsDenoised");

	return m_ShadowsDenoised[outputIndex].View;
}

void RaytracingPass::UpdateShadowsDenoiseTextures(uint32_t width, uint32_t height)
{
	bool recreated = false;
	RaytracingPassLocal::UpdateRWTextureResources(m_ShadowsHistory[0], width, height, TextureInternalFormat::RGBA16F, "Raytracing/ShadowsHistory0", recreated);
	RaytracingPassLocal::UpdateRWTextureResources(m_ShadowsHistory[1], width, height, TextureInternalFormat::RGBA16F, "Raytracing/ShadowsHistory1", recreated);
	RaytracingPassLocal::UpdateRWTextureResources(m_ShadowsDenoised[0], width, height, TextureInternalFormat::RG16F, "Raytracing/ShadowsDenoised0", recreated);
	RaytracingPassLocal::UpdateRWTextureResources(m_ShadowsDenoised[1], width, height, TextureInternalFormat::RG16F, "Raytracing/ShadowsDenoised1", recreated);

	if (recreated)
		m_ShadowsHistoryValid = false;
}

void RaytracingPass::ClearShadowsDenoiseTextures()
{
	for (int i = 0; i < 2; ++i)
	{
		m_ShadowsHistory[i].Clear();
		m_ShadowsDenoised[i].Clear();
	}
	m_ShadowsHistoryValid = false;
}

void RaytracingPass::ExecutePrimaryRaysDebug(const RenderData& renderData)
{
	if (!m_PrimaryRaysDebugEnabled && !m_PrimaryRaysDebugInstancesEnabled && !m_PrimaryRaysDebugUVEnabled)
		return;

	Profiler::Marker _("RaytracingPass::ExecutePrimaryRaysDebug");

	if (!m_PrimaryRaysDebugShader || !m_PrimaryRaysDebugShader->IsValid())
		return;

	GraphicsBackendRenderTargetDescriptor colorTargetDescriptor{};
	colorTargetDescriptor.Texture = renderData.CameraColorTarget.Texture->GetBackendTexture();
	colorTargetDescriptor.Attachment = FramebufferAttachment::COLOR_ATTACHMENT0;
	colorTargetDescriptor.LoadAction = LoadAction::CLEAR;

	GraphicsBackend::Current()->AttachRenderTarget(colorTargetDescriptor);
	GraphicsBackend::Current()->AttachRenderTarget(GraphicsBackendRenderTargetDescriptor::EmptyDepth());

	GraphicsBackend::Current()->BeginRenderPass("RaytracingPass::ExecutePrimaryRaysDebug");
	{
		Profiler::GPUMarker gpuMarker("RaytracingPass::ExecutePrimaryRaysDebug");

		struct
		{
			Vector2UI TargetSize;
			uint32_t Mode;
			float Padding0;
		} constants;

		constants.TargetSize = Vector2UI(renderData.CameraColorTarget.Texture->GetWidth(), renderData.CameraColorTarget.Texture->GetHeight());

		// Keep in sync with PRIMARY_RAYS_DEBUG_MODE_* in primary_rays_debug.hlsl
		enum PrimaryRaysDebugMode : uint32_t
		{
			ALBEDO = 0,
			INSTANCES = 1,
			UV = 2,
		};

		if (m_PrimaryRaysDebugUVEnabled)
			constants.Mode = UV;
		else if (m_PrimaryRaysDebugInstancesEnabled)
			constants.Mode = INSTANCES;
		else
			constants.Mode = ALBEDO;

		if (!m_PrimaryRaysDebugDataBuffer)
		{
			GraphicsBackendBufferDescriptor bufferDescriptor{};
			bufferDescriptor.Size = sizeof(constants);
			bufferDescriptor.AllowCPUWrites = true;
			m_PrimaryRaysDebugDataBuffer = std::make_shared<GraphicsBuffer>(bufferDescriptor, "Raytracing/PrimaryRaysDebugBuffer", nullptr);
		}

		m_PrimaryRaysDebugDataBuffer->SetData(&constants, 0, sizeof(constants));

		GraphicsBackend::Current()->SetDepthState(GraphicsBackendDepthDescriptor::Disabled());
		GraphicsBackend::Current()->SetBlendState(GraphicsBackendBlendDescriptor{});

		m_RaytracingScene->BindResources();
		GraphicsBackend::Current()->BindConstantBuffer(m_PrimaryRaysDebugDataBuffer->GetBackendBuffer(), 0, 0, sizeof(constants));

		const std::shared_ptr<Mesh> fullscreenMesh = Mesh::GetFullscreenMesh();
		GraphicsBackend::Current()->UseProgram(m_PrimaryRaysDebugShader->GetProgram(fullscreenMesh));
		GraphicsBackend::Current()->DrawElements(fullscreenMesh->GetGraphicsBackendGeometry(), fullscreenMesh->GetPrimitiveType(), fullscreenMesh->GetElementsCount(), fullscreenMesh->GetIndicesDataType());

	}
	GraphicsBackend::Current()->EndRenderPass();
}

void RaytracingPass::LoadShaders(bool reload)
{
	m_PrimaryRaysDebugShader = Resources::LoadShader("core_resources/shaders/raytracing/primary_rays_debug", { "_RECEIVE_SHADOWS" }, reload);
	m_RaytracedShadowsShaders[0] = Resources::LoadShader("core_resources/shaders/raytracing/raytraced_shadows", {}, reload);
	m_RaytracedShadowsShaders[1] = Resources::LoadShader("core_resources/shaders/raytracing/raytraced_shadows", {"RAYTRACED_SOFT_SHADOWS"}, reload);
	m_ShadowsDenoiseTemporalShader = Resources::LoadShader("core_resources/shaders/raytracing/raytraced_shadows_denoise_temporal", {}, reload);
	m_ShadowsDenoiseSpatialShader = Resources::LoadShader("core_resources/shaders/raytracing/raytraced_shadows_denoise_spatial", {}, reload);
}
