#include "raytracing_reflections.h"
#include "raytracing_denoiser.h"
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

RaytracingReflections::RaytracingReflections(const std::shared_ptr<RaytracingScene>& rtScene, const std::shared_ptr<RaytracingProbes>& raytracingProbes, const std::shared_ptr<ShadowCasterPass>& shadowCasterPass) :
	m_Enabled(true),
	m_ActiveThisFrame(false),
	m_MaxDistance(100.0f),
	m_AlbedoMinMip(1.0f),
	m_AlbedoMaxMip(6.0f),
	m_ConeScale(1.0f),
	m_RaytracingScene(rtScene),
	m_RaytracingProbes(raytracingProbes),
	m_ShadowCasterPass(shadowCasterPass),
	m_Rng(std::random_device{}())
{
	DeveloperConsole::AddCommand(L"Raytracing.Reflections.Enabled", &m_Enabled);
	DeveloperConsole::AddCommand(L"Raytracing.Reflections.MaxDistance", &m_MaxDistance);
	DeveloperConsole::AddCommand(L"Raytracing.Reflections.AlbedoMinMip", &m_AlbedoMinMip);
	DeveloperConsole::AddCommand(L"Raytracing.Reflections.AlbedoMaxMip", &m_AlbedoMaxMip);
	DeveloperConsole::AddCommand(L"Raytracing.Reflections.ConeScale", &m_ConeScale);

	RaytracingDenoiser::Settings denoiseSettings{};
	denoiseSettings.Diffuse = false;
	denoiseSettings.SpatialIterations = 3;
	denoiseSettings.BlurRadius = 16.0f;
	denoiseSettings.MaxHistory = 16;
	denoiseSettings.FullHistoryRoughness = 0.3f;
	m_Denoiser = std::make_unique<RaytracingDenoiser>("Reflections", denoiseSettings);

	GraphicsBackendBufferDescriptor bufferDescriptor{};
	bufferDescriptor.Size = 256;
	bufferDescriptor.AllowCPUWrites = true;
	m_DataBuffer = std::make_shared<RingBuffer>(bufferDescriptor, "Raytracing/ReflectionsData");

	m_BlueNoiseTexture.Texture = Resources::Load<Texture>("core_resources/textures/noise/blue_noise");

	GraphicsBackendTextureViewDescriptor noiseTextureViewDescriptor{};
	noiseTextureViewDescriptor.Format = m_BlueNoiseTexture.Texture->GetTextureDescriptor().Format;
	m_BlueNoiseTexture.View = std::make_shared<TextureView>(m_BlueNoiseTexture.Texture, noiseTextureViewDescriptor, "Raytracing/ReflectionsBlueNoiseTextureView");

	m_FileWatcher.AddFile("core_resources/shaders/raytracing/raytraced_reflections_trace.hlsl");
	m_FileWatcher.AddFile("core_resources/shaders/raytracing/raytracing_common.h");
	m_FileWatcher.AddFile("core_resources/shaders/raytracing/probes_sample.h");
	m_FileWatcher.AddFile("core_resources/shaders/common/lighting.h");

	LoadShaders(false);
}

// Defined here, where RaytracingDenoiser is complete
RaytracingReflections::~RaytracingReflections() = default;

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

	const uint32_t width = renderData.CameraDepthTarget.Texture->GetWidth();
	const uint32_t height = renderData.CameraDepthTarget.Texture->GetHeight();
	UpdateTextures(width, height);
	m_Denoiser->Prepare(width, height);
}

void RaytracingReflections::Execute(const RenderData& renderData)
{
	m_Result = nullptr;

	if (!m_ActiveThisFrame || !m_TraceTarget.Texture)
		return;
	if (!m_TraceShader || !m_TraceShader->IsValid())
	{
		m_Denoiser->InvalidateHistory();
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
			float AlbedoMinMip;
			float AlbedoMaxMip;
			float ConeScale;

			Vector2UI NoiseOffset;
			uint32_t BlueNoiseSize;
			float Padding1;
		} traceData{};

		// The blue noise texture is square
		const uint32_t blueNoiseSize = std::max(m_BlueNoiseTexture.Texture->GetWidth(), 1u);
		// A new blue noise offset every frame lets temporal accumulation see different directions
		std::uniform_int_distribution<uint32_t> noiseOffsetDistribution(0, blueNoiseSize - 1);

		traceData.TargetSize = Vector2UI(width, height);
		traceData.InvTargetSize = Vector2(1.0f / width, 1.0f / height);
		traceData.MaxDistance = std::max(m_MaxDistance, 0.01f);
		traceData.AlbedoMinMip = std::max(m_AlbedoMinMip, 0.0f);
		traceData.AlbedoMaxMip = std::max(m_AlbedoMaxMip, 0.0f);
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
		GraphicsBackend::Current()->BindTexture(m_BlueNoiseTexture.View->GetBackendTextureView(), 11);
		GraphicsBackend::Current()->BindRWTexture(m_TraceTarget.RWView->GetBackendTextureView(), 0);

		GraphicsBackend::Current()->UseProgram(m_TraceShader->GetProgram());
		GraphicsBackend::Current()->Dispatch(width, height, 1);
	}
	GraphicsBackend::Current()->EndComputePass();

	TextureViewer::RegisterTexture(m_TraceTarget.View, "Raytracing/Reflections");

	m_Result = m_Denoiser->Execute(renderData, m_TraceTarget);
	if (!m_Result)
		m_Result = m_TraceTarget.View;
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
	if (m_TraceTarget.Texture && m_TraceTarget.Texture->GetWidth() == width && m_TraceTarget.Texture->GetHeight() == height)
		return;

	constexpr TextureInternalFormat format = TextureInternalFormat::RGBA16F;
	const std::string name = "Raytracing/Reflections";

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

	m_TraceTarget.Texture = std::make_shared<Texture>(descriptor, name);
	m_TraceTarget.View = std::make_shared<TextureView>(m_TraceTarget.Texture, viewDescriptor, name + "_View");

	viewDescriptor.ReadWrite = true;
	m_TraceTarget.RWView = std::make_shared<TextureView>(m_TraceTarget.Texture, viewDescriptor, name + "_RWView");
}

void RaytracingReflections::ClearTextures()
{
	m_TraceTarget.Clear();
	m_Denoiser->Clear();
	m_Result = nullptr;
}

void RaytracingReflections::LoadShaders(bool reload)
{
	m_TraceShader = Resources::LoadShader("core_resources/shaders/raytracing/raytraced_reflections_trace", {"_RECEIVE_SHADOWS"}, reload);
}
