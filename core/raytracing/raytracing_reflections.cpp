#include "raytracing_reflections.h"
#include "raytracing_scene.h"
#include "raytracing_probes.h"
#include "developer_console/developer_console.h"
#include "editor/profiler/profiler.h"
#include "editor/texture_viewer/texture_viewer.h"
#include "graphics/graphics.h"
#include "graphics/render_data.h"
#include "graphics/passes/shadow_caster_pass.h"
#include "graphics_backend_api.h"
#include "graphics_buffer/ring_buffer.h"
#include "global_constants.h"
#include "resources/resources.h"
#include "shader/shader.h"
#include "texture/texture.h"
#include "types/graphics_backend_buffer_descriptor.h"
#include "vector2/vector2.h"

#include <algorithm>
#include <string>

namespace RaytracingReflectionsLocal
{
	// Upper bound for the console variable
	constexpr int k_MaxDenoiseSpatialIterations = 5;
	// Trace, temporal and spatial dispatches each need their own constant buffer slice
	constexpr int k_MaxDispatches = 2 + k_MaxDenoiseSpatialIterations;

	constexpr TextureInternalFormat k_Format = TextureInternalFormat::RGBA16F;

	void UpdateRWTextureResources(TextureResources& textureResources, uint32_t width, uint32_t height, const std::string& name, bool& outRecreated)
	{
		if (textureResources.Texture && textureResources.Texture->GetWidth() == width && textureResources.Texture->GetHeight() == height)
			return;

		GraphicsBackendTextureDescriptor descriptor{};
		descriptor.Type = TextureType::TEXTURE_2D;
		descriptor.Width = width;
		descriptor.Height = height;
		descriptor.MipLevels = 1;
		descriptor.Format = k_Format;
		descriptor.Linear = true;
		descriptor.ReadWrite = true;

		GraphicsBackendTextureViewDescriptor viewDescriptor{};
		viewDescriptor.Format = k_Format;

		textureResources.Texture = std::make_shared<Texture>(descriptor, name);
		textureResources.View = std::make_shared<TextureView>(textureResources.Texture, viewDescriptor, name + "_View");

		viewDescriptor.ReadWrite = true;
		textureResources.RWView = std::make_shared<TextureView>(textureResources.Texture, viewDescriptor, name + "_RWView");

		outRecreated = true;
	}
}

RaytracingReflections::RaytracingReflections(const std::shared_ptr<RaytracingScene>& rtScene, const std::shared_ptr<RaytracingProbes>& raytracingProbes, const std::shared_ptr<ShadowCasterPass>& shadowCasterPass) :
	m_Enabled(true),
	m_ActiveThisFrame(false),
	m_MaxDistance(100.0f),
	m_AlbedoMipLevel(0.0f),
	m_ConeScale(1.0f),
	m_DenoiseEnabled(true),
	m_DenoiseSpatialIterations(3),
	m_DenoiseBlurRadius(16.0f),
	m_DenoiseMaxHistory(16),
	m_DenoiseFullHistoryRoughness(0.3f),
	m_HistoryIndex(0),
	m_HistoryValid(false),
	m_RaytracingScene(rtScene),
	m_RaytracingProbes(raytracingProbes),
	m_ShadowCasterPass(shadowCasterPass),
	m_Rng(std::random_device{}())
{
	DeveloperConsole::AddCommand(L"Raytracing.Reflections.Enabled", &m_Enabled);
	DeveloperConsole::AddCommand(L"Raytracing.Reflections.MaxDistance", &m_MaxDistance);
	DeveloperConsole::AddCommand(L"Raytracing.Reflections.AlbedoMip", &m_AlbedoMipLevel);
	DeveloperConsole::AddCommand(L"Raytracing.Reflections.ConeScale", &m_ConeScale);
	DeveloperConsole::AddCommand(L"Raytracing.Reflections.Denoise", &m_DenoiseEnabled);
	DeveloperConsole::AddCommand(L"Raytracing.Reflections.Denoise.SpatialIterations", &m_DenoiseSpatialIterations);
	DeveloperConsole::AddCommand(L"Raytracing.Reflections.Denoise.BlurRadius", &m_DenoiseBlurRadius);
	DeveloperConsole::AddCommand(L"Raytracing.Reflections.Denoise.MaxHistory", &m_DenoiseMaxHistory);
	DeveloperConsole::AddCommand(L"Raytracing.Reflections.Denoise.FullHistoryRoughness", &m_DenoiseFullHistoryRoughness);

	GraphicsBackendBufferDescriptor bufferDescriptor{};
	bufferDescriptor.Size = 256 * RaytracingReflectionsLocal::k_MaxDispatches;
	bufferDescriptor.AllowCPUWrites = true;
	m_DataBuffer = std::make_shared<RingBuffer>(bufferDescriptor, "Raytracing/ReflectionsData");

	m_BlueNoiseTexture.Texture = Resources::Load<Texture>("core_resources/textures/noise/blue_noise");

	GraphicsBackendTextureViewDescriptor noiseTextureViewDescriptor{};
	noiseTextureViewDescriptor.Format = m_BlueNoiseTexture.Texture->GetTextureDescriptor().Format;
	m_BlueNoiseTexture.View = std::make_shared<TextureView>(m_BlueNoiseTexture.Texture, noiseTextureViewDescriptor, "Raytracing/ReflectionsBlueNoiseTextureView");

	m_FileWatcher.AddFile("core_resources/shaders/raytracing/raytraced_reflections_trace.hlsl");
	m_FileWatcher.AddFile("core_resources/shaders/raytracing/raytraced_reflections_denoise_temporal.hlsl");
	m_FileWatcher.AddFile("core_resources/shaders/raytracing/raytraced_reflections_denoise_spatial.hlsl");
	m_FileWatcher.AddFile("core_resources/shaders/raytracing/raytracing_denoise_common.h");
	m_FileWatcher.AddFile("core_resources/shaders/raytracing/raytracing_common.h");
	m_FileWatcher.AddFile("core_resources/shaders/raytracing/probes_sample.h");
	m_FileWatcher.AddFile("core_resources/shaders/common/lighting.h");

	LoadShaders(false);
}

void RaytracingReflections::Prepare(RenderData& renderData)
{
	if (m_FileWatcher.FilesChanged())
		LoadShaders(true);

	m_ActiveThisFrame = m_Enabled;
	if (!m_ActiveThisFrame)
	{
		ClearTextures();
		return;
	}

	UpdateTextures(renderData.CameraDepthTarget.Texture->GetWidth(), renderData.CameraDepthTarget.Texture->GetHeight());
}

void RaytracingReflections::Execute(const RenderData& renderData)
{
	m_Result = nullptr;

	if (!m_ActiveThisFrame || !m_TraceTarget.Texture)
		return;
	if (!m_TraceShader || !m_TraceShader->IsValid())
	{
		m_HistoryValid = false;
		return;
	}

	Profiler::Marker _("RaytracingReflections::Execute");

	const uint32_t width = m_TraceTarget.Texture->GetWidth();
	const uint32_t height = m_TraceTarget.Texture->GetHeight();

	GraphicsBackend::Current()->BeginComputePass("RaytracingReflections::Trace");
	{
		Profiler::GPUMarker gpuMarker("RaytracingReflections::Trace");

		Graphics::SetCameraData(renderData.ViewMatrix, renderData.ProjectionMatrix, renderData.NearPlane, renderData.FarPlane);

		struct
		{
			Vector2UI TargetSize;
			Vector2 InvTargetSize;

			float MaxDistance;
			float AlbedoMipLevel;
			float ConeScale;
			uint32_t BlueNoiseSize;

			Vector2UI NoiseOffset;
			Vector2 Padding1;
		} traceData{};

		// The blue noise texture is square
		const uint32_t blueNoiseSize = std::max(m_BlueNoiseTexture.Texture->GetWidth(), 1u);
		// A new blue noise offset every frame lets temporal accumulation see different directions
		std::uniform_int_distribution<uint32_t> noiseOffsetDistribution(0, blueNoiseSize - 1);

		traceData.TargetSize = Vector2UI(width, height);
		traceData.InvTargetSize = Vector2(1.0f / width, 1.0f / height);
		traceData.MaxDistance = std::max(m_MaxDistance, 0.01f);
		traceData.AlbedoMipLevel = std::max(m_AlbedoMipLevel, 0.0f);
		traceData.ConeScale = std::max(m_ConeScale, 0.0f);
		traceData.BlueNoiseSize = blueNoiseSize;
		traceData.NoiseOffset = Vector2UI(noiseOffsetDistribution(m_Rng), noiseOffsetDistribution(m_Rng));

		const uint64_t offset = m_DataBuffer->SetData(&traceData, 0, sizeof(traceData));
		GraphicsBackend::Current()->BindConstantBuffer(m_DataBuffer->GetBackendBuffer(), 0, offset, sizeof(traceData));

		m_RaytracingScene->BindResources();
		if (m_RaytracingProbes)
			m_RaytracingProbes->BindResources();
		if (m_ShadowCasterPass)
			m_ShadowCasterPass->BindShadowMaps();

		GraphicsBackend::Current()->BindTexture(renderData.CameraDepthTarget.View->GetBackendTextureView(), 0);
		GraphicsBackend::Current()->BindTexture(renderData.GBuffers[1].View->GetBackendTextureView(), 1);
		GraphicsBackend::Current()->BindTexture(renderData.GBuffers[0].View->GetBackendTextureView(), 2);
		GraphicsBackend::Current()->BindTexture(m_BlueNoiseTexture.View->GetBackendTextureView(), 10);
		GraphicsBackend::Current()->BindRWTexture(m_TraceTarget.RWView->GetBackendTextureView(), 0);

		GraphicsBackend::Current()->UseProgram(m_TraceShader->GetProgram());
		GraphicsBackend::Current()->Dispatch(width, height, 1);
	}
	GraphicsBackend::Current()->EndComputePass();

	TextureViewer::RegisterTexture(m_TraceTarget.View, "Raytracing/Reflections");

	m_Result = m_DenoiseEnabled ? ExecuteDenoise(renderData) : nullptr;
	if (!m_Result)
	{
		m_Result = m_TraceTarget.View;
		m_HistoryValid = false;
	}
}

std::shared_ptr<TextureView> RaytracingReflections::ExecuteDenoise(const RenderData& renderData)
{
	if (!m_History[0].Texture)
		return nullptr;
	if (!m_DenoiseTemporalShader || !m_DenoiseTemporalShader->IsValid() || !m_DenoiseSpatialShader || !m_DenoiseSpatialShader->IsValid())
		return nullptr;

	Profiler::Marker _("RaytracingReflections::ExecuteDenoise");

	const uint32_t width = m_TraceTarget.Texture->GetWidth();
	const uint32_t height = m_TraceTarget.Texture->GetHeight();

	const uint32_t prevHistoryIndex = m_HistoryIndex;
	const uint32_t historyIndex = 1 - prevHistoryIndex;
	const Matrix4x4 viewProjMatrix = Graphics::GetGPUProjectionMatrix(renderData.ProjectionMatrix) * renderData.ViewMatrix;
	// Same as _InvVPMatrix in the camera data: takes depth in [0, 1]
	Matrix4x4 depthRemap = Matrix4x4::Identity();
	depthRemap.m22 = 2.0f;
	depthRemap.m32 = -1.0f;
	const Matrix4x4 invViewProjMatrix = (renderData.ProjectionMatrix * renderData.ViewMatrix).Invert() * depthRemap;
	const int spatialIterations = std::clamp(m_DenoiseSpatialIterations, 0, RaytracingReflectionsLocal::k_MaxDenoiseSpatialIterations);

	uint32_t outputIndex = 0;

	GraphicsBackend::Current()->BeginComputePass("RaytracingReflections::Denoise");
	{
		Profiler::GPUMarker gpuMarker("RaytracingReflections::Denoise");

		// Temporal accumulation
		{
			struct
			{
				Matrix4x4 PrevVPMatrix;
				Matrix4x4 PrevInvVPMatrix;

				Vector2UI TargetSize;
				Vector2 InvTargetSize;

				float MaxHistoryLength;
				float FullHistoryRoughness;
				uint32_t ResetHistory;
				float Padding0;
			} temporalData{};

			temporalData.PrevVPMatrix = m_PrevViewProjMatrix;
			temporalData.PrevInvVPMatrix = m_PrevInvViewProjMatrix;
			temporalData.TargetSize = Vector2UI(width, height);
			temporalData.InvTargetSize = Vector2(1.0f / width, 1.0f / height);
			temporalData.MaxHistoryLength = static_cast<float>(std::max(m_DenoiseMaxHistory, 1));
			temporalData.FullHistoryRoughness = m_DenoiseFullHistoryRoughness;
			temporalData.ResetHistory = m_HistoryValid ? 0 : 1;

			const uint64_t offset = m_DataBuffer->SetData(&temporalData, 0, sizeof(temporalData));
			GraphicsBackend::Current()->BindConstantBuffer(m_DataBuffer->GetBackendBuffer(), 0, offset, sizeof(temporalData));

			GraphicsBackend::Current()->BindTexture(m_TraceTarget.View->GetBackendTextureView(), 0);
			GraphicsBackend::Current()->BindTexture(renderData.CameraDepthTarget.View->GetBackendTextureView(), 1);
			GraphicsBackend::Current()->BindTexture(m_History[prevHistoryIndex].View->GetBackendTextureView(), 2);
			GraphicsBackend::Current()->BindTexture(renderData.PrevCameraDepthTarget.View->GetBackendTextureView(), 3);
			GraphicsBackend::Current()->BindTexture(renderData.GBuffers[0].View->GetBackendTextureView(), 4);
			GraphicsBackend::Current()->BindRWTexture(m_History[historyIndex].RWView->GetBackendTextureView(), 0);
			GraphicsBackend::Current()->BindRWTexture(m_Denoised[outputIndex].RWView->GetBackendTextureView(), 1);

			GraphicsBackend::Current()->UseProgram(m_DenoiseTemporalShader->GetProgram());
			GraphicsBackend::Current()->Dispatch(width, height, 1);
		}

		// Spatial filter, the tap spacing doubles every iteration
		for (int i = 0; i < spatialIterations; ++i)
		{
			struct
			{
				Vector2UI TargetSize;
				int32_t StepSize;
				float BlurRadius;

				Vector2 InvTargetSize;
				Vector2 Padding0;
			} spatialData{};

			spatialData.TargetSize = Vector2UI(width, height);
			spatialData.StepSize = 1 << i;
			spatialData.BlurRadius = std::max(m_DenoiseBlurRadius, 0.0f);
			spatialData.InvTargetSize = Vector2(1.0f / width, 1.0f / height);

			const uint64_t offset = m_DataBuffer->SetData(&spatialData, 0, sizeof(spatialData));
			GraphicsBackend::Current()->BindConstantBuffer(m_DataBuffer->GetBackendBuffer(), 0, offset, sizeof(spatialData));

			const uint32_t inputIndex = outputIndex;
			outputIndex = 1 - outputIndex;

			GraphicsBackend::Current()->BindTexture(m_Denoised[inputIndex].View->GetBackendTextureView(), 0);
			GraphicsBackend::Current()->BindTexture(renderData.CameraDepthTarget.View->GetBackendTextureView(), 1);
			GraphicsBackend::Current()->BindTexture(renderData.GBuffers[1].View->GetBackendTextureView(), 2);
			GraphicsBackend::Current()->BindTexture(renderData.GBuffers[0].View->GetBackendTextureView(), 3);
			GraphicsBackend::Current()->BindRWTexture(m_Denoised[outputIndex].RWView->GetBackendTextureView(), 0);

			GraphicsBackend::Current()->UseProgram(m_DenoiseSpatialShader->GetProgram());
			GraphicsBackend::Current()->Dispatch(width, height, 1);
		}
	}
	GraphicsBackend::Current()->EndComputePass();

	m_PrevViewProjMatrix = viewProjMatrix;
	m_PrevInvViewProjMatrix = invViewProjMatrix;
	m_HistoryIndex = historyIndex;
	m_HistoryValid = true;

	TextureViewer::RegisterTexture(m_History[historyIndex].View, "Raytracing/ReflectionsHistory");
	TextureViewer::RegisterTexture(m_Denoised[outputIndex].View, "Raytracing/ReflectionsDenoised");

	return m_Denoised[outputIndex].View;
}

bool RaytracingReflections::BindResources() const
{
	if (!m_Result)
		return false;

	GraphicsBackend::Current()->BindTexture(m_Result->GetBackendTextureView(), GlobalConstants::TextureIndex::RT_REFLECTIONS);
	return true;
}

void RaytracingReflections::UpdateTextures(uint32_t width, uint32_t height)
{
	bool recreated = false;
	RaytracingReflectionsLocal::UpdateRWTextureResources(m_TraceTarget, width, height, "Raytracing/Reflections", recreated);

	if (!m_DenoiseEnabled)
	{
		ClearDenoiseTextures();
		return;
	}

	RaytracingReflectionsLocal::UpdateRWTextureResources(m_History[0], width, height, "Raytracing/ReflectionsHistory0", recreated);
	RaytracingReflectionsLocal::UpdateRWTextureResources(m_History[1], width, height, "Raytracing/ReflectionsHistory1", recreated);
	RaytracingReflectionsLocal::UpdateRWTextureResources(m_Denoised[0], width, height, "Raytracing/ReflectionsDenoised0", recreated);
	RaytracingReflectionsLocal::UpdateRWTextureResources(m_Denoised[1], width, height, "Raytracing/ReflectionsDenoised1", recreated);

	if (recreated)
		m_HistoryValid = false;
}

void RaytracingReflections::ClearTextures()
{
	m_TraceTarget.Clear();
	ClearDenoiseTextures();
	m_Result = nullptr;
}

void RaytracingReflections::ClearDenoiseTextures()
{
	for (int i = 0; i < 2; ++i)
	{
		m_History[i].Clear();
		m_Denoised[i].Clear();
	}
	m_HistoryValid = false;
}

void RaytracingReflections::LoadShaders(bool reload)
{
	m_TraceShader = Resources::LoadShader("core_resources/shaders/raytracing/raytraced_reflections_trace", {"_RECEIVE_SHADOWS"}, reload);
	m_DenoiseTemporalShader = Resources::LoadShader("core_resources/shaders/raytracing/raytraced_reflections_denoise_temporal", {}, reload);
	m_DenoiseSpatialShader = Resources::LoadShader("core_resources/shaders/raytracing/raytraced_reflections_denoise_spatial", {}, reload);
}
