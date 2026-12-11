#include "raytracing_probes.h"
#include "developer_console/developer_console.h"
#include "resources/resources.h"
#include "editor/profiler/profiler.h"
#include "graphics_backend_api.h"
#include "raytracing_scene.h"
#include "enums/load_action.h"
#include "graphics/graphics.h"
#include "graphics/render_data.h"
#include "texture/texture.h"
#include "types/graphics_backend_buffer_descriptor.h"
#include "types/graphics_backend_render_target_descriptor.h"
#include "graphics_buffer/graphics_buffer.h"
#include "graphics_buffer/graphics_buffer_view.h"
#include "mesh/mesh.h"
#include "editor/texture_viewer/texture_viewer.h"
#include "input/input.h"
#include "global_constants.h"

namespace RaytracingProbesLocal
{
	constexpr uint32_t k_ProbesPerAtlasRow = 128;
	constexpr uint32_t k_ProbesBorderSize = 2;
}

RaytracingProbes::RaytracingProbes(const std::shared_ptr<RaytracingScene>& rtScene) :
	m_RaytracingProbesEnabled(true),
	m_DebugDrawProbes(false),
	m_DebugDrawCascadeProbes{},
	m_DebugDrawProbeGI(false),
	m_ProbeSpacing{2.0f, 8.0f},
	m_ProbesGridSize(32, 8, 32),
	m_ProbesPerUpdate(1024),
	m_NextUpdateProbeIndex(0),
	m_ProbeLightSize(8),
	m_ProbeLightPadding(0),
	m_RaytracingScene(rtScene)
{
	DeveloperConsole::AddCommand(L"Raytracing.Probes.Enabled", &m_RaytracingProbesEnabled);
	DeveloperConsole::AddCommand(L"Raytracing.Probes.Debug.DrawProbes", &m_DebugDrawProbes);
	DeveloperConsole::AddCommand(L"Raytracing.Probes.Debug.DrawProbes.0", &m_DebugDrawCascadeProbes[0]);
	DeveloperConsole::AddCommand(L"Raytracing.Probes.Debug.DrawProbes.1", &m_DebugDrawCascadeProbes[1]);
	DeveloperConsole::AddCommand(L"Raytracing.Probes.Debug.DrawGI", &m_DebugDrawProbeGI);
	DeveloperConsole::AddCommand(L"Raytracing.Probes.Spacing.0", &m_ProbeSpacing[0]);
	DeveloperConsole::AddCommand(L"Raytracing.Probes.Spacing.1", &m_ProbeSpacing[1]);
	DeveloperConsole::AddCommand(L"Raytracing.Probes.GridSize.X", &m_ProbesGridSize.x);
	DeveloperConsole::AddCommand(L"Raytracing.Probes.GridSize.Y", &m_ProbesGridSize.y);
	DeveloperConsole::AddCommand(L"Raytracing.Probes.GridSize.Z", &m_ProbesGridSize.z);
	DeveloperConsole::AddCommand(L"Raytracing.Probes.UpdatePerFrame", &m_ProbesPerUpdate);
	DeveloperConsole::AddCommand(L"Raytracing.Probes.LightSize", &m_ProbeLightSize);
	DeveloperConsole::AddCommand(L"Raytracing.Probes.LightPadding", &m_ProbeLightPadding);

	m_SphereMesh = Resources::Load<Mesh>("core_resources/models/sphere");

	m_BlueNoiseTexture.Texture = Resources::Load<Texture>("core_resources/textures/noise/blue_noise");

	GraphicsBackendTextureViewDescriptor noiseTextureViewDescriptor{};
	noiseTextureViewDescriptor.Format = m_BlueNoiseTexture.Texture->GetTextureDescriptor().Format;
	m_BlueNoiseTexture.View = std::make_shared<TextureView>(m_BlueNoiseTexture.Texture, noiseTextureViewDescriptor, "RaytracingProbes/BlueNoiseTextureView");

	GraphicsBackendBufferDescriptor bufferDescriptor{};
	bufferDescriptor.Size = sizeof(ProbesData);
	bufferDescriptor.AllowCPUWrites = true;
	m_ProbesDataBuffer = std::make_shared<GraphicsBuffer>(bufferDescriptor, "RaytracingProbesData");

	m_FileWatcher.AddFile("core_resources/shaders/raytracing/raytracing_probe_trace.hlsl");
	m_FileWatcher.AddFile("core_resources/shaders/raytracing/raytracing_probe_integrate.hlsl");
	m_FileWatcher.AddFile("core_resources/shaders/raytracing/raytracing_probe_add_border.hlsl");
	m_FileWatcher.AddFile("core_resources/shaders/raytracing/raytracing_debug_draw_probes.hlsl");
	m_FileWatcher.AddFile("core_resources/shaders/raytracing/raytracing_debug_draw_probe_gi.hlsl");
	m_FileWatcher.AddFile("core_resources/shaders/raytracing/probes_common.h");
	m_FileWatcher.AddFile("core_resources/shaders/raytracing/probes_sample.h");
	m_FileWatcher.AddFile("core_resources/shaders/common/lighting.h");

	LoadShaders(false);
}

void RaytracingProbes::Prepare(RenderData& renderData)
{
	if (!m_RaytracingProbesEnabled)
	{
		Shader::RemoveGlobalDefine("PROBE_GI");

		ClearTextureResources();
		return;
	}

	Shader::AddGlobalDefine("PROBE_GI");

	Profiler::Marker _("RaytracingProbes::Prepare");

	if (m_FileWatcher.FilesChanged())
	{
		LoadShaders(true);
		ClearTextureResources();
	}

	const uint32_t probesPerCascade = GetProbesPerCascade();
	const uint32_t probesCount = probesPerCascade * k_CascadesCount;
	const uint32_t paddedLightSize = m_ProbeLightSize + m_ProbeLightPadding;
	const uint32_t paddedLightSizeWithBorder = paddedLightSize + RaytracingProbesLocal::k_ProbesBorderSize;

	const uint32_t probesPerRow = RaytracingProbesLocal::k_ProbesPerAtlasRow;
	const uint32_t atlasRows = std::max<uint32_t>((probesPerCascade + probesPerRow - 1) / probesPerRow, 1);
	const uint32_t tempAtlasRows = std::max<uint32_t>((m_ProbesPerUpdate + probesPerRow - 1) / probesPerRow, 1);

	const uint32_t atlasWidth = probesPerRow * paddedLightSizeWithBorder;
	const uint32_t atlasHeight = atlasRows * paddedLightSizeWithBorder;
	const uint32_t tempAtlasWidth = std::min<uint32_t>(m_ProbesPerUpdate, probesPerRow) * paddedLightSize;
	const uint32_t tempAtlasHeight = tempAtlasRows * paddedLightSize;

	// One array slice per cascade
	UpdateTextureResources(m_ProbeLightAtlas, TextureType::TEXTURE_2D_ARRAY, atlasWidth, atlasHeight, k_CascadesCount, TextureInternalFormat::RGBA16F, "ProbeLightAtlas");
	UpdateTextureResources(m_ProbeDepthAtlas, TextureType::TEXTURE_2D_ARRAY, atlasWidth, atlasHeight, k_CascadesCount, TextureInternalFormat::RG16F, "ProbeDepthAtlas");
	UpdateTextureResources(m_ProbeTempLightAtlas, TextureType::TEXTURE_2D, tempAtlasWidth, tempAtlasHeight, 1, TextureInternalFormat::RGBA16F, "ProbeTempLightAtlas");
	UpdateTextureResources(m_ProbeTempDepthAtlas, TextureType::TEXTURE_2D, tempAtlasWidth, tempAtlasHeight, 1, TextureInternalFormat::R16F, "ProbeTempDepthAtlas");

	Vector3I prevGridOffsets[k_CascadesCount];
	const Vector3 cameraPos = renderData.ViewMatrix.Invert().GetPosition();
	for (uint32_t i = 0; i < k_CascadesCount; ++i)
	{
		prevGridOffsets[i] = m_ProbesGridOffset[i];

		const Vector3 cameraGridPos = cameraPos / m_ProbeSpacing[i];
		m_ProbesGridOffset[i] = Vector3I(static_cast<int>(std::floor(cameraGridPos.x)), static_cast<int>(std::floor(cameraGridPos.y)), static_cast<int>(std::floor(cameraGridPos.z)));
	}

	CollectUpdateProbeIndices(prevGridOffsets);
}

void RaytracingProbes::Execute(const RenderData& renderData)
{
	if (!m_RaytracingProbesEnabled || !m_ProbeTraceShader || !m_ProbeTraceShader->IsValid() || !m_ProbeIntegrateShader || !m_ProbeIntegrateShader->IsValid())
		return;

	const uint32_t updateProbesCount = static_cast<uint32_t>(m_UpdateProbeIndices.size());
	if (updateProbesCount == 0)
		return;

	Profiler::Marker _("RaytracingProbes::Execute");

	GraphicsBackend::Current()->BeginComputePass("RaytracingProbes::Execute");
	{
		Profiler::GPUMarker gpuMarker("RaytracingProbes::Execute");

		m_RaytracingScene->BindResources();
		UpdateProbesData();

		BindResources();

		UploadUpdateProbeIndices();
		GraphicsBackend::Current()->BindBuffer(m_UpdateProbeIndicesBufferView->GetBackendBufferView(), 0);

		// Trace
		GraphicsBackend::Current()->BindRWTexture(m_ProbeTempLightAtlas.RWView->GetBackendTextureView(), 0);
		GraphicsBackend::Current()->BindRWTexture(m_ProbeTempDepthAtlas.RWView->GetBackendTextureView(), 1);
		GraphicsBackend::Current()->UseProgram(m_ProbeTraceShader->GetProgram());
		GraphicsBackend::Current()->Dispatch(m_ProbeLightSize * updateProbesCount, m_ProbeLightSize, 1);

		// Integrate
		GraphicsBackend::Current()->BindTexture(m_ProbeTempLightAtlas.View->GetBackendTextureView(), 0);
		GraphicsBackend::Current()->BindTexture(m_ProbeTempDepthAtlas.View->GetBackendTextureView(), 1);
		GraphicsBackend::Current()->BindRWTexture(m_ProbeLightAtlas.RWView->GetBackendTextureView(), 0);
		GraphicsBackend::Current()->BindRWTexture(m_ProbeDepthAtlas.RWView->GetBackendTextureView(), 1);
		GraphicsBackend::Current()->UseProgram(m_ProbeIntegrateShader->GetProgram());
		GraphicsBackend::Current()->Dispatch(m_ProbeLightSize * updateProbesCount, m_ProbeLightSize, 1);

		// Add border
		GraphicsBackend::Current()->UseProgram(m_ProbeAddBorderShader->GetProgram());
		GraphicsBackend::Current()->Dispatch(updateProbesCount, 1, 1);
	}
	GraphicsBackend::Current()->EndComputePass();

	TextureViewer::RegisterTexture(m_ProbeTempLightAtlas.View, "Raytracing/ProbeTempLightAtlas");
	TextureViewer::RegisterTexture(m_ProbeTempDepthAtlas.View, "Raytracing/ProbeTempDepthAtlas");
	TextureViewer::RegisterTexture(m_ProbeLightAtlas.View, "Raytracing/ProbeLightAtlas");
	TextureViewer::RegisterTexture(m_ProbeDepthAtlas.View, "Raytracing/ProbeDepthAtlas");
}

void RaytracingProbes::ExecuteDebug(const RenderData& renderData)
{
	if (!m_RaytracingProbesEnabled)
		return;

	Profiler::Marker _("RaytracingProbes::ExecuteDebug");

	Graphics::SetCameraData(renderData.ViewMatrix, renderData.ProjectionMatrix, renderData.NearPlane, renderData.FarPlane);

	struct DebugData
	{
		Vector2I MouseCoord;
		Vector2 InvTargetSize;

		uint32_t DrawCascadesMask;
		uint32_t Padding0;
		uint32_t Padding1;
		uint32_t Padding2;
	} debugData{};

	if (!m_ProbesDebugDataBuffer)
	{
		GraphicsBackendBufferDescriptor descriptor{};
		descriptor.Size = sizeof(debugData);
		descriptor.AllowCPUWrites = true;

		m_ProbesDebugDataBuffer = std::make_shared<GraphicsBuffer>(descriptor, "RaytracingProbesDebugData");
	}

	debugData.MouseCoord = Vector2I(Input::GetMousePosition().x, Input::GetMousePosition().y);
	debugData.InvTargetSize = Vector2(1.0f / renderData.CameraDepthTarget.Texture->GetWidth(), 1.0f / renderData.CameraDepthTarget.Texture->GetHeight());

	// DrawProbes shows every cascade, DrawProbes.N adds only cascade N
	for (uint32_t i = 0; i < k_CascadesCount; ++i)
	{
		if (m_DebugDrawProbes || m_DebugDrawCascadeProbes[i])
			debugData.DrawCascadesMask |= 1u << i;
	}

	m_ProbesDebugDataBuffer->SetData(&debugData, 0, sizeof(debugData));

	UpdateProbesData();

	if (debugData.DrawCascadesMask != 0 && m_DebugDrawProbesShader && m_DebugDrawProbesShader->IsValid())
	{
		Profiler::Marker _("RaytracingProbes::DebugDrawProbes");

		const GraphicsBackendRenderTargetDescriptor colorTargetDescriptor{ .Attachment = FramebufferAttachment::COLOR_ATTACHMENT0, .Texture = renderData.CameraColorTarget.Texture->GetBackendTexture(), .LoadAction = LoadAction::LOAD };
		const GraphicsBackendRenderTargetDescriptor depthTargetDescriptor{ .Attachment = FramebufferAttachment::DEPTH_STENCIL_ATTACHMENT, .Texture = renderData.CameraDepthTarget.Texture->GetBackendTexture(), .LoadAction = LoadAction::LOAD };

		GraphicsBackend::Current()->AttachRenderTarget(colorTargetDescriptor);
		GraphicsBackend::Current()->AttachRenderTarget(depthTargetDescriptor);

		GraphicsBackend::Current()->BeginRenderPass("RaytracingProbes::DebugDrawProbes");
		{
			Profiler::GPUMarker gpuMarker("RaytracingProbes::DebugDrawProbes");

			BindResources();
			GraphicsBackend::Current()->BindConstantBuffer(m_ProbesDebugDataBuffer->GetBackendBuffer(), 1, 0, sizeof(debugData));
			GraphicsBackend::Current()->BindTexture(renderData.CameraDepthTarget.View->GetBackendTextureView(), 1);

			const uint32_t probesCount = GetProbesPerCascade() * k_CascadesCount;

			GraphicsBackend::Current()->UseProgram(m_DebugDrawProbesShader->GetProgram(m_SphereMesh));
			GraphicsBackend::Current()->DrawElementsInstanced(m_SphereMesh->GetGraphicsBackendGeometry(), m_SphereMesh->GetPrimitiveType(), m_SphereMesh->GetIndexCount(), m_SphereMesh->GetIndicesDataType(), probesCount);
		}
		GraphicsBackend::Current()->EndRenderPass();
	}

	if (m_DebugDrawProbeGI && m_DebugDrawProbeGIShader && m_DebugDrawProbeGIShader->IsValid())
	{
		Profiler::Marker _("RaytracingProbes::DebugDrawProbeGI");

		const uint32_t width = renderData.Viewport.x;
		const uint32_t height = renderData.Viewport.y;
		if (!m_DebugProbeGITarget.Texture || m_DebugProbeGITarget.Texture->GetWidth() != width || m_DebugProbeGITarget.Texture->GetHeight() != height)
		{
			GraphicsBackendTextureDescriptor descriptor;
			descriptor.Type = TextureType::TEXTURE_2D;
			descriptor.Format = TextureInternalFormat::RGBA16F;
			descriptor.Width = width;
			descriptor.Height = height;
			descriptor.Linear = true;
			descriptor.RenderTarget = true;

			GraphicsBackendTextureViewDescriptor viewDescriptor;
			viewDescriptor.Format = descriptor.Format;

			m_DebugProbeGITarget.Texture = std::make_shared<Texture>(descriptor, "DebugProbeGITarget");
			m_DebugProbeGITarget.View = std::make_shared<TextureView>(m_DebugProbeGITarget.Texture, viewDescriptor, "DebugProbeGITarget_View");
		}

		const GraphicsBackendRenderTargetDescriptor colorDescriptor{ .Attachment = FramebufferAttachment::COLOR_ATTACHMENT0, .Texture = m_DebugProbeGITarget.Texture->GetBackendTexture(), .LoadAction = LoadAction::CLEAR };

		GraphicsBackend::Current()->AttachRenderTarget(colorDescriptor);
		GraphicsBackend::Current()->AttachRenderTarget(GraphicsBackendRenderTargetDescriptor::EmptyDepth());

		GraphicsBackend::Current()->BeginRenderPass("RaytracingProbes::DebugDrawProbeGI");
		{
			Profiler::GPUMarker gpuMarker("RaytracingProbes::DebugDrawProbeGI", GPUQueue::RENDER);

			GraphicsBackend::Current()->SetDepthState(GraphicsBackendDepthDescriptor::Disabled());

			BindResources();
			GraphicsBackend::Current()->BindTexture(renderData.GBuffers[1].View->GetBackendTextureView(), 0);
			GraphicsBackend::Current()->BindTexture(renderData.CameraDepthTarget.View->GetBackendTextureView(), 1);
			GraphicsBackend::Current()->BindConstantBuffer(m_ProbesDebugDataBuffer->GetBackendBuffer(), 1, 0, sizeof(debugData));

			const std::shared_ptr<Mesh> fullscreenMesh = Mesh::GetFullscreenMesh();
			GraphicsBackend::Current()->UseProgram(m_DebugDrawProbeGIShader->GetProgram(fullscreenMesh));
			GraphicsBackend::Current()->DrawElements(fullscreenMesh->GetGraphicsBackendGeometry(), fullscreenMesh->GetPrimitiveType(), fullscreenMesh->GetElementsCount(), fullscreenMesh->GetIndicesDataType());
		}
		GraphicsBackend::Current()->EndRenderPass();

		TextureViewer::RegisterTexture(m_DebugProbeGITarget.View, "Raytracing/DebugProbeGI");
	}
}

void RaytracingProbes::BindResources() const
{
	if (!m_RaytracingProbesEnabled)
		return;

	GraphicsBackend::Current()->BindTextureSampler(m_ProbeLightAtlas.View->GetBackendTextureView(), m_ProbeLightAtlas.Texture->GetBackendSampler(), GlobalConstants::TextureIndex::PROBE_LIGHT);
	GraphicsBackend::Current()->BindTexture(m_ProbeDepthAtlas.View->GetBackendTextureView(), GlobalConstants::TextureIndex::PROBE_DISTANCES);
	GraphicsBackend::Current()->BindTexture(m_BlueNoiseTexture.View->GetBackendTextureView(), GlobalConstants::TextureIndex::PROBE_BLUE_NOISE);
	GraphicsBackend::Current()->BindConstantBuffer(m_ProbesDataBuffer->GetBackendBuffer(), GlobalConstants::ConstantBufferIndex::PROBE_DATA, 0, sizeof(ProbesData));
}

void RaytracingProbes::LoadShaders(bool reload)
{
	m_ProbeTraceShader = Resources::LoadShader("core_resources/shaders/raytracing/raytracing_probe_trace", {"_RECEIVE_SHADOWS"}, reload);
	m_ProbeIntegrateShader = Resources::LoadShader("core_resources/shaders/raytracing/raytracing_probe_integrate", {}, reload);
	m_ProbeAddBorderShader = Resources::LoadShader("core_resources/shaders/raytracing/raytracing_probe_add_border", {}, reload);
	m_DebugDrawProbesShader = Resources::LoadShader("core_resources/shaders/raytracing/raytracing_debug_draw_probes", {}, reload);
	m_DebugDrawProbeGIShader = Resources::LoadShader("core_resources/shaders/raytracing/raytracing_debug_draw_probe_gi", {"DEFERRED_LIGHTING", "PROBE_GI"}, reload);
}

void RaytracingProbes::UpdateProbesData() const
{
	ProbesData data{};
	const uint32_t probesPerCascade = GetProbesPerCascade();

	data.GridSize = m_ProbesGridSize;
	data.ProbesPerCascade = probesPerCascade;
	data.ProbesPerRow = RaytracingProbesLocal::k_ProbesPerAtlasRow;
	data.ProbeCount = probesPerCascade * k_CascadesCount;
	data.CascadesCount = k_CascadesCount;
	data.ProbeLightSize = m_ProbeLightSize;
	data.ProbesUpdatePerFrame = static_cast<uint32_t>(m_UpdateProbeIndices.size());
	data.ProbeLightPaddedSize = m_ProbeLightSize + m_ProbeLightPadding;
	data.InvProbeAtlasSize = Vector2(1.0f / m_ProbeLightAtlas.Texture->GetWidth(), 1.0f / m_ProbeLightAtlas.Texture->GetHeight());
	data.BlueNoiseSize = m_BlueNoiseTexture.Texture->GetWidth(); // Blue noise texture is square

	for (uint32_t i = 0; i < k_CascadesCount; ++i)
	{
		data.Cascades[i].GridCenter = Vector3(m_ProbesGridOffset[i]) * m_ProbeSpacing[i];
		data.Cascades[i].Spacing = m_ProbeSpacing[i];
		data.Cascades[i].GridOffset = m_ProbesGridOffset[i];
		data.Cascades[i].ProbeIndexOffset = probesPerCascade * i;
	}

	m_ProbesDataBuffer->SetData(&data, 0, sizeof(data));
}

uint32_t RaytracingProbes::GetProbesPerCascade() const
{
	return m_ProbesGridSize.x * m_ProbesGridSize.y * m_ProbesGridSize.z;
}

void RaytracingProbes::CollectUpdateProbeIndices(const Vector3I* prevGridOffsets)
{
	m_UpdateProbeIndices.clear();

	const uint32_t probesPerCascade = GetProbesPerCascade();
	const uint32_t probesCount = probesPerCascade * k_CascadesCount;
	if (probesCount == 0)
		return;

	const uint32_t updateCount = std::min(m_ProbesPerUpdate, probesCount);
	m_UpdateProbeIndices.reserve(updateCount);
	m_IsProbeQueuedForUpdate.assign(probesCount, false);

	// Probes that wrapped to the other side of a moved cascade go first, the ones that don't fit into the budget are skipped
	for (uint32_t i = 0; i < k_CascadesCount && m_UpdateProbeIndices.size() < updateCount; ++i)
		CollectMovedProbeIndices(i, prevGridOffsets[i], updateCount);

	// Spend the rest of the budget on round-robin updates
	m_NextUpdateProbeIndex %= probesCount;

	uint32_t visitedCount = 0;
	while (m_UpdateProbeIndices.size() < updateCount && visitedCount < probesCount)
	{
		const uint32_t probeIndex = (m_NextUpdateProbeIndex + visitedCount) % probesCount;
		++visitedCount;

		if (!m_IsProbeQueuedForUpdate[probeIndex])
			m_UpdateProbeIndices.push_back(probeIndex);
	}

	m_NextUpdateProbeIndex = (m_NextUpdateProbeIndex + visitedCount) % probesCount;
}

void RaytracingProbes::CollectMovedProbeIndices(uint32_t cascade, const Vector3I& prevGridOffset, uint32_t updateCount)
{
	const Vector3I& gridOffset = m_ProbesGridOffset[cascade];
	const Vector3I delta(gridOffset.x - prevGridOffset.x, gridOffset.y - prevGridOffset.y, gridOffset.z - prevGridOffset.z);
	if (delta.x == 0 && delta.y == 0 && delta.z == 0)
		return;

	// After moving by delta, local indices on the leading side of the grid hold probes that weren't in the cascade before
	const auto isNewLocalIndex = [](int localIndex, int delta, int size)
	{
		return delta > 0 ? localIndex >= size - delta : localIndex < -delta;
	};

	const auto positiveMod = [](int a, int n)
	{
		return ((a % n) + n) % n;
	};

	const Vector3I& size = m_ProbesGridSize;
	const uint32_t cascadeIndexOffset = GetProbesPerCascade() * cascade;

	for (int z = 0; z < size.z; ++z)
	{
		const bool newZ = isNewLocalIndex(z, delta.z, size.z);
		for (int y = 0; y < size.y; ++y)
		{
			const bool newY = isNewLocalIndex(y, delta.y, size.y);
			for (int x = 0; x < size.x; ++x)
			{
				if (!newZ && !newY && !isNewLocalIndex(x, delta.x, size.x))
					continue;

				// Same as LocalToStorageGridIndex and FlattenProbeGridIndex in probes_common.h
				const int storageX = positiveMod(x + gridOffset.x, size.x);
				const int storageY = positiveMod(y + gridOffset.y, size.y);
				const int storageZ = positiveMod(z + gridOffset.z, size.z);
				const uint32_t probeIndex = cascadeIndexOffset + storageX + storageY * size.x + storageZ * size.x * size.y;

				m_IsProbeQueuedForUpdate[probeIndex] = true;
				m_UpdateProbeIndices.push_back(probeIndex);

				if (m_UpdateProbeIndices.size() >= updateCount)
					return;
			}
		}
	}
}

void RaytracingProbes::UploadUpdateProbeIndices()
{
	const uint32_t count = static_cast<uint32_t>(m_UpdateProbeIndices.size());
	const uint32_t size = count * sizeof(uint32_t);
	if (!m_UpdateProbeIndicesBuffer || m_UpdateProbeIndicesBuffer->GetSize() < size)
	{
		GraphicsBackendBufferDescriptor descriptor{};
		descriptor.Size = size;
		descriptor.AllowCPUWrites = true;

		m_UpdateProbeIndicesBuffer = std::make_shared<GraphicsBuffer>(descriptor, "RaytracingProbesUpdateIndices");
		m_UpdateProbeIndicesBufferView = std::make_shared<GraphicsBufferView>(m_UpdateProbeIndicesBuffer, GraphicsBackendBufferViewDescriptor::Structured(count, sizeof(uint32_t), 0, false), "RaytracingProbesUpdateIndicesView");
	}

	m_UpdateProbeIndicesBuffer->SetData(m_UpdateProbeIndices.data(), 0, size);
}

void RaytracingProbes::UpdateTextureResources(TextureResources& textureResources, TextureType type, uint32_t width, uint32_t height, uint32_t depth, TextureInternalFormat format, const std::string& name) const
{
	GraphicsBackendTextureDescriptor descriptor{};
	descriptor.Type = type;
	descriptor.Linear = true;
	descriptor.ReadWrite = true;
	descriptor.Format = format;
	descriptor.Width = width;
	descriptor.Height = height;
	descriptor.Depth = depth;

	if (textureResources.Texture && textureResources.Texture->GetTextureDescriptor() == descriptor)
		return;

	GraphicsBackendTextureViewDescriptor viewDescriptor{};
	viewDescriptor.Format = format;

	textureResources.Texture = std::make_shared<Texture>(descriptor, name);
	textureResources.View = std::make_shared<TextureView>(textureResources.Texture, viewDescriptor, name + "_View");

	viewDescriptor.ReadWrite = true;
	textureResources.RWView = std::make_shared<TextureView>(textureResources.Texture, viewDescriptor, name + "_RWView");
}

void RaytracingProbes::ClearTextureResources()
{
	m_ProbeLightAtlas.Clear();
	m_ProbeDepthAtlas.Clear();
	m_ProbeTempLightAtlas.Clear();
	m_ProbeTempDepthAtlas.Clear();
}
