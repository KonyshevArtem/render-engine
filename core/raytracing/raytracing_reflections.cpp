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
	// Upper bound for the console variable, also sizes the constant buffer: one trace slice plus one per downsample
	constexpr int k_MaxMipLevels = 12;

	uint32_t GetFullMipChainLength(uint32_t width, uint32_t height)
	{
		uint32_t levels = 1;
		for (uint32_t size = std::max(width, height); size > 1; size >>= 1)
			++levels;
		return levels;
	}
}

RaytracingReflections::RaytracingReflections(const std::shared_ptr<RaytracingScene>& rtScene, const std::shared_ptr<RaytracingProbes>& raytracingProbes, const std::shared_ptr<ShadowCasterPass>& shadowCasterPass) :
	m_Enabled(true),
	m_ActiveThisFrame(false),
	m_HasResult(false),
	m_MaxMipLevels(7),
	m_MaxDistance(100.0f),
	m_AlbedoMipLevel(0.0f),
	m_RaytracingScene(rtScene),
	m_RaytracingProbes(raytracingProbes),
	m_ShadowCasterPass(shadowCasterPass)
{
	DeveloperConsole::AddCommand(L"Raytracing.Reflections.Enabled", &m_Enabled);
	DeveloperConsole::AddCommand(L"Raytracing.Reflections.MaxMips", &m_MaxMipLevels);
	DeveloperConsole::AddCommand(L"Raytracing.Reflections.MaxDistance", &m_MaxDistance);
	DeveloperConsole::AddCommand(L"Raytracing.Reflections.AlbedoMip", &m_AlbedoMipLevel);

	GraphicsBackendBufferDescriptor bufferDescriptor{};
	bufferDescriptor.Size = 256 * (1 + RaytracingReflectionsLocal::k_MaxMipLevels);
	bufferDescriptor.AllowCPUWrites = true;
	m_DataBuffer = std::make_shared<RingBuffer>(bufferDescriptor, "Raytracing/ReflectionsData");

	m_FileWatcher.AddFile("core_resources/shaders/raytracing/raytraced_reflections_trace.hlsl");
	m_FileWatcher.AddFile("core_resources/shaders/raytracing/raytraced_reflections_downsample.hlsl");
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
	m_HasResult = false;

	if (!m_ActiveThisFrame || !m_ReflectionsTarget.Texture)
		return;
	if (!m_TraceShader || !m_TraceShader->IsValid() || !m_DownsampleShader || !m_DownsampleShader->IsValid())
		return;

	Profiler::Marker _("RaytracingReflections::Execute");

	const uint32_t width = m_ReflectionsTarget.Texture->GetWidth();
	const uint32_t height = m_ReflectionsTarget.Texture->GetHeight();
	const uint32_t mipLevels = static_cast<uint32_t>(m_MipRWViews.size());

	GraphicsBackend::Current()->BeginComputePass("RaytracingReflections::Execute");
	{
		Profiler::GPUMarker gpuMarker("RaytracingReflections::Execute");

		Graphics::SetCameraData(renderData.ViewMatrix, renderData.ProjectionMatrix, renderData.NearPlane, renderData.FarPlane);

		// Trace into mip 0
		{
			struct
			{
				Vector2UI TargetSize;
				Vector2 InvTargetSize;

				float MaxDistance;
				float AlbedoMipLevel;
				Vector2 Padding0;
			} traceData{};

			traceData.TargetSize = Vector2UI(width, height);
			traceData.InvTargetSize = Vector2(1.0f / width, 1.0f / height);
			traceData.MaxDistance = std::max(m_MaxDistance, 0.01f);
			traceData.AlbedoMipLevel = std::max(m_AlbedoMipLevel, 0.0f);

			const uint64_t offset = m_DataBuffer->SetData(&traceData, 0, sizeof(traceData));
			GraphicsBackend::Current()->BindConstantBuffer(m_DataBuffer->GetBackendBuffer(), 0, offset, sizeof(traceData));

			m_RaytracingScene->BindResources();
			if (m_RaytracingProbes)
				m_RaytracingProbes->BindResources();
			if (m_ShadowCasterPass)
				m_ShadowCasterPass->BindShadowMaps();

			GraphicsBackend::Current()->BindTexture(renderData.CameraDepthTarget.View->GetBackendTextureView(), 0);
			GraphicsBackend::Current()->BindTexture(renderData.GBuffers[1].View->GetBackendTextureView(), 1);
			GraphicsBackend::Current()->BindRWTexture(m_MipRWViews[0]->GetBackendTextureView(), 0);

			GraphicsBackend::Current()->UseProgram(m_TraceShader->GetProgram());
			GraphicsBackend::Current()->Dispatch(width, height, 1);
		}

		// Each mip is a 2x2 box filter of the previous one
		for (uint32_t mip = 1; mip < mipLevels; ++mip)
		{
			struct
			{
				Vector2UI SourceSize;
				Vector2UI DestinationSize;
			} downsampleData{};

			downsampleData.SourceSize = Vector2UI(std::max(width >> (mip - 1), 1u), std::max(height >> (mip - 1), 1u));
			downsampleData.DestinationSize = Vector2UI(std::max(width >> mip, 1u), std::max(height >> mip, 1u));

			const uint64_t offset = m_DataBuffer->SetData(&downsampleData, 0, sizeof(downsampleData));
			GraphicsBackend::Current()->BindConstantBuffer(m_DataBuffer->GetBackendBuffer(), 0, offset, sizeof(downsampleData));

			GraphicsBackend::Current()->BindRWTexture(m_MipRWViews[mip - 1]->GetBackendTextureView(), 0);
			GraphicsBackend::Current()->BindRWTexture(m_MipRWViews[mip]->GetBackendTextureView(), 1);

			GraphicsBackend::Current()->UseProgram(m_DownsampleShader->GetProgram());
			GraphicsBackend::Current()->Dispatch(downsampleData.DestinationSize.x, downsampleData.DestinationSize.y, 1);
		}
	}
	GraphicsBackend::Current()->EndComputePass();

	m_HasResult = true;

	TextureViewer::RegisterTexture(m_ReflectionsTarget.View, "Raytracing/Reflections");
}

bool RaytracingReflections::BindResources() const
{
	if (!m_HasResult)
		return false;

	GraphicsBackend::Current()->BindTexture(m_ReflectionsTarget.View->GetBackendTextureView(), GlobalConstants::TextureIndex::RT_REFLECTIONS);
	GraphicsBackend::Current()->BindSampler(m_ReflectionsTarget.Texture->GetBackendSampler(), GlobalConstants::SamplerIndex::RT_REFLECTIONS_SAMPLER);
	return true;
}

void RaytracingReflections::UpdateTextures(uint32_t width, uint32_t height)
{
	const uint32_t maxMipLevels = static_cast<uint32_t>(std::clamp(m_MaxMipLevels, 1, RaytracingReflectionsLocal::k_MaxMipLevels));
	const uint32_t mipLevels = std::min(maxMipLevels, RaytracingReflectionsLocal::GetFullMipChainLength(width, height));

	if (m_ReflectionsTarget.Texture && m_ReflectionsTarget.Texture->GetWidth() == width && m_ReflectionsTarget.Texture->GetHeight() == height && m_ReflectionsTarget.Texture->GetMipLevels() == mipLevels)
		return;

	constexpr TextureInternalFormat format = TextureInternalFormat::RGBA16F;
	const std::string name = "Raytracing/Reflections";

	GraphicsBackendTextureDescriptor descriptor{};
	descriptor.Type = TextureType::TEXTURE_2D;
	descriptor.Width = width;
	descriptor.Height = height;
	descriptor.MipLevels = mipLevels;
	descriptor.Format = format;
	descriptor.Linear = true;
	descriptor.ReadWrite = true;

	m_ReflectionsTarget.Texture = std::make_shared<Texture>(descriptor, name);
	m_ReflectionsTarget.Texture->SetWrapMode(TextureWrapMode::CLAMP_TO_EDGE);
	m_ReflectionsTarget.Texture->SetFilteringMode(TextureFilteringMode::LINEAR_MIPMAP_LINEAR);

	GraphicsBackendTextureViewDescriptor viewDescriptor{};
	viewDescriptor.Format = format;
	m_ReflectionsTarget.View = std::make_shared<TextureView>(m_ReflectionsTarget.Texture, viewDescriptor, name + "_View");

	m_MipRWViews.clear();
	viewDescriptor.ReadWrite = true;
	for (uint32_t mip = 0; mip < mipLevels; ++mip)
	{
		viewDescriptor.MipLevel = mip;
		m_MipRWViews.push_back(std::make_shared<TextureView>(m_ReflectionsTarget.Texture, viewDescriptor, name + "_RWView_Mip" + std::to_string(mip)));
	}
	m_ReflectionsTarget.RWView = m_MipRWViews[0];
}

void RaytracingReflections::ClearTextures()
{
	m_ReflectionsTarget.Clear();
	m_MipRWViews.clear();
	m_HasResult = false;
}

void RaytracingReflections::LoadShaders(bool reload)
{
	m_TraceShader = Resources::LoadShader("core_resources/shaders/raytracing/raytraced_reflections_trace", {"_RECEIVE_SHADOWS"}, reload);
	m_DownsampleShader = Resources::LoadShader("core_resources/shaders/raytracing/raytraced_reflections_downsample", {}, reload);
}
