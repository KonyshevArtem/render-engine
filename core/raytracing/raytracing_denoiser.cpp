#include "raytracing_denoiser.h"
#include "developer_console/developer_console.h"
#include "editor/profiler/profiler.h"
#include "editor/texture_viewer/texture_viewer.h"
#include "graphics/graphics.h"
#include "graphics/render_data.h"
#include "graphics_backend_api.h"
#include "graphics_buffer/ring_buffer.h"
#include "resources/resources.h"
#include "shader/shader.h"
#include "texture/texture.h"
#include "types/graphics_backend_buffer_descriptor.h"
#include "vector2/vector2.h"

#include <algorithm>
#include <vector>

namespace RaytracingDenoiserLocal
{
	// Upper bound for the console variable
	constexpr int k_MaxSpatialIterations = 5;
	// Temporal and spatial dispatches each need their own constant buffer slice
	constexpr int k_MaxDispatches = 1 + k_MaxSpatialIterations;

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

RaytracingDenoiser::RaytracingDenoiser(const std::string& name, const Settings& settings) :
	m_Name(name),
	m_PassName("RaytracingDenoiser::" + name),
	m_Enabled(true),
	m_Settings(settings),
	m_HistoryIndex(0),
	m_HistoryValid(false)
{
	const std::wstring prefix = L"Raytracing." + std::wstring(name.begin(), name.end()) + L".Denoise";
	DeveloperConsole::AddCommand(prefix, &m_Enabled);
	DeveloperConsole::AddCommand(prefix + L".SpatialIterations", &m_Settings.SpatialIterations);
	DeveloperConsole::AddCommand(prefix + L".BlurRadius", &m_Settings.BlurRadius);
	DeveloperConsole::AddCommand(prefix + L".MaxHistory", &m_Settings.MaxHistory);
	// Every pixel counts as roughness 1 for diffuse lighting
	if (!m_Settings.Diffuse)
		DeveloperConsole::AddCommand(prefix + L".FullHistoryRoughness", &m_Settings.FullHistoryRoughness);

	GraphicsBackendBufferDescriptor bufferDescriptor{};
	bufferDescriptor.Size = 256 * RaytracingDenoiserLocal::k_MaxDispatches;
	bufferDescriptor.AllowCPUWrites = true;
	m_DataBuffer = std::make_shared<RingBuffer>(bufferDescriptor, "Raytracing/" + name + "DenoiseData");

	m_FileWatcher.AddFile("core_resources/shaders/raytracing/raytracing_denoise_temporal.hlsl");
	m_FileWatcher.AddFile("core_resources/shaders/raytracing/raytracing_denoise_spatial.hlsl");
	m_FileWatcher.AddFile("core_resources/shaders/raytracing/raytracing_denoise_common.h");

	LoadShaders(false);
}

void RaytracingDenoiser::Prepare(uint32_t width, uint32_t height)
{
	if (m_FileWatcher.FilesChanged())
		LoadShaders(true);

	if (!m_Enabled)
	{
		Clear();
		return;
	}

	bool recreated = false;
	RaytracingDenoiserLocal::UpdateRWTextureResources(m_History[0], width, height, "Raytracing/" + m_Name + "History0", recreated);
	RaytracingDenoiserLocal::UpdateRWTextureResources(m_History[1], width, height, "Raytracing/" + m_Name + "History1", recreated);
	RaytracingDenoiserLocal::UpdateRWTextureResources(m_Denoised[0], width, height, "Raytracing/" + m_Name + "Denoised0", recreated);
	RaytracingDenoiserLocal::UpdateRWTextureResources(m_Denoised[1], width, height, "Raytracing/" + m_Name + "Denoised1", recreated);

	if (recreated)
		m_HistoryValid = false;
}

void RaytracingDenoiser::Clear()
{
	for (int i = 0; i < 2; ++i)
	{
		m_History[i].Clear();
		m_Denoised[i].Clear();
	}
	m_HistoryValid = false;
}

void RaytracingDenoiser::InvalidateHistory()
{
	m_HistoryValid = false;
}

std::shared_ptr<TextureView> RaytracingDenoiser::Execute(const RenderData& renderData, const TextureResources& noisyInput)
{
	if (!m_Enabled || !m_History[0].Texture || !noisyInput.Texture)
	{
		m_HistoryValid = false;
		return nullptr;
	}
	if (!m_TemporalShader || !m_TemporalShader->IsValid() || !m_SpatialShader || !m_SpatialShader->IsValid())
	{
		m_HistoryValid = false;
		return nullptr;
	}

	Profiler::Marker _("RaytracingDenoiser::Execute");

	const uint32_t width = noisyInput.Texture->GetWidth();
	const uint32_t height = noisyInput.Texture->GetHeight();

	const uint32_t prevHistoryIndex = m_HistoryIndex;
	const uint32_t historyIndex = 1 - prevHistoryIndex;
	const Matrix4x4 viewProjMatrix = Graphics::GetGPUProjectionMatrix(renderData.ProjectionMatrix) * renderData.ViewMatrix;
	// Same as _InvVPMatrix in the camera data: takes depth in [0, 1]
	Matrix4x4 depthRemap = Matrix4x4::Identity();
	depthRemap.m22 = 2.0f;
	depthRemap.m32 = -1.0f;
	const Matrix4x4 invViewProjMatrix = (renderData.ProjectionMatrix * renderData.ViewMatrix).Invert() * depthRemap;
	const int spatialIterations = std::clamp(m_Settings.SpatialIterations, 0, RaytracingDenoiserLocal::k_MaxSpatialIterations);

	uint32_t outputIndex = 0;

	GraphicsBackend::Current()->BeginComputePass(m_PassName);
	{
		Profiler::GPUMarker gpuMarker(m_PassName.c_str());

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
				float FullHistoryRoughness;
				uint32_t ResetHistory;
				float Padding0;
			} temporalData{};

			temporalData.PrevVPMatrix = m_PrevViewProjMatrix;
			temporalData.PrevInvVPMatrix = m_PrevInvViewProjMatrix;
			temporalData.TargetSize = Vector2UI(width, height);
			temporalData.InvTargetSize = Vector2(1.0f / width, 1.0f / height);
			temporalData.MaxHistoryLength = static_cast<float>(std::max(m_Settings.MaxHistory, 1));
			temporalData.FullHistoryRoughness = m_Settings.FullHistoryRoughness;
			temporalData.ResetHistory = m_HistoryValid ? 0 : 1;

			const uint64_t offset = m_DataBuffer->SetData(&temporalData, 0, sizeof(temporalData));
			GraphicsBackend::Current()->BindConstantBuffer(m_DataBuffer->GetBackendBuffer(), 0, offset, sizeof(temporalData));

			GraphicsBackend::Current()->BindTexture(noisyInput.View->GetBackendTextureView(), 0);
			GraphicsBackend::Current()->BindTexture(renderData.CameraDepthTarget.View->GetBackendTextureView(), 1);
			GraphicsBackend::Current()->BindTexture(m_History[prevHistoryIndex].View->GetBackendTextureView(), 2);
			GraphicsBackend::Current()->BindTexture(renderData.PrevCameraDepthTarget.View->GetBackendTextureView(), 3);
			GraphicsBackend::Current()->BindTexture(renderData.GBuffers[0].View->GetBackendTextureView(), 4);
			GraphicsBackend::Current()->BindRWTexture(m_History[historyIndex].RWView->GetBackendTextureView(), 0);
			GraphicsBackend::Current()->BindRWTexture(m_Denoised[outputIndex].RWView->GetBackendTextureView(), 1);

			GraphicsBackend::Current()->UseProgram(m_TemporalShader->GetProgram());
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
			spatialData.BlurRadius = std::max(m_Settings.BlurRadius, 0.0f);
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

			GraphicsBackend::Current()->UseProgram(m_SpatialShader->GetProgram());
			GraphicsBackend::Current()->Dispatch(width, height, 1);
		}
	}
	GraphicsBackend::Current()->EndComputePass();

	m_PrevViewProjMatrix = viewProjMatrix;
	m_PrevInvViewProjMatrix = invViewProjMatrix;
	m_HistoryIndex = historyIndex;
	m_HistoryValid = true;

	TextureViewer::RegisterTexture(m_History[historyIndex].View, "Raytracing/" + m_Name + "History");
	TextureViewer::RegisterTexture(m_Denoised[outputIndex].View, "Raytracing/" + m_Name + "Denoised");

	return m_Denoised[outputIndex].View;
}

void RaytracingDenoiser::LoadShaders(bool reload)
{
	std::vector<std::string> defines;
	if (m_Settings.Diffuse)
		defines.emplace_back("DIFFUSE");

	m_TemporalShader = Resources::LoadShader("core_resources/shaders/raytracing/raytracing_denoise_temporal", defines, reload);
	m_SpatialShader = Resources::LoadShader("core_resources/shaders/raytracing/raytracing_denoise_spatial", defines, reload);
}
