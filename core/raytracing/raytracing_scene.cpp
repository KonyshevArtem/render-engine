#include "raytracing_scene.h"
#include "global_constants.h"
#include "graphics_backend_api.h"
#include "editor/profiler/profiler.h"
#include "mesh/mesh.h"
#include "renderer/renderer.h"
#include "developer_console/developer_console.h"
#include "types/graphics_backend_blas_descriptor.h"
#include "types/graphics_backend_buffer_descriptor.h"
#include "types/graphics_backend_raytracing_instance_descriptor.h"
#include "types/graphics_backend_sampler_descriptor.h"
#include "material/material.h"
#include "shader/shader.h"
#include "texture/texture.h"
#include "texture/texture_view.h"

#include <algorithm>

namespace RaytracingSceneLocal
{
	const std::string k_AlbedoTextureName = "_Albedo";

	const TextureView* GetAlbedoTextureView(const Material* material)
	{
		if (!material || !material->GetShader())
			return nullptr;

		const std::unordered_map<std::string, GraphicsBackendTextureInfo>& shaderTextures = material->GetShader()->GetTextures();
		const auto shaderTextureIt = shaderTextures.find(k_AlbedoTextureName);
		if (shaderTextureIt == shaderTextures.end())
			return nullptr;

		const std::unordered_map<uint32_t, TextureResources>& materialTextures = material->GetTextures();
		const auto materialTextureIt = materialTextures.find(shaderTextureIt->second.Binding);
		if (materialTextureIt == materialTextures.end())
			return nullptr;

		return materialTextureIt->second.View.get();
	}
}

RaytracingScene::RaytracingScene() :
	m_RecreateBLASes(false),
	m_BLASesPerFrameLimit(10),
	m_RTMaterialsDirty(true)
{
	DeveloperConsole::AddCommand(L"Raytracing.Debug.RecreateBLASes", &m_RecreateBLASes);
	DeveloperConsole::AddCommand(L"Raytracing.Debug.BLASPerFrameLimit", &m_BLASesPerFrameLimit);

	GraphicsBackendSamplerDescriptor samplerDescriptor{};
	samplerDescriptor.FilteringMode = TextureFilteringMode::LINEAR;
	samplerDescriptor.WrapMode = TextureWrapMode::REPEAT;
	m_BilinearSampler = GraphicsBackend::Current()->CreateSampler(samplerDescriptor, "RT_BilinearSampler");

	const std::shared_ptr<Texture> whiteTexture = Texture::White();
	GraphicsBackendTextureViewDescriptor whiteTextureViewDescriptor{};
	whiteTextureViewDescriptor.Format = whiteTexture->GetTextureDescriptor().Format;
	m_WhiteTextureView = std::make_shared<TextureView>(whiteTexture, whiteTextureViewDescriptor, "RT_WhiteTextureView");

	m_RTMaterials.emplace_back();
	UpdateRTMaterialData(nullptr, k_DefaultRTMaterialIndex, true);
}

RaytracingScene::~RaytracingScene()
{
	GraphicsBackend::Current()->DeleteSampler(m_BilinearSampler);
}


void RaytracingScene::Prepare(RenderData& renderData)
{
	Profiler::Marker _("RaytracingScene::Prepare");

	m_PendingBLASes.clear();
	m_TLASInstances.clear();
	m_PerInstanceData.clear();

	RemoveExpiredRTMaterials();

    for (const std::shared_ptr<Renderer>& renderer : renderData.Renderers)
	{
		if (!renderer)
			continue;

		std::shared_ptr<DrawableGeometry> geometry = renderer->GetGeometry();
		if (!geometry)
			continue;

		const std::shared_ptr<Mesh> mesh = std::dynamic_pointer_cast<Mesh, DrawableGeometry>(geometry);
		if (!mesh)
			continue;

        if (!mesh->BLAS.IsValid() || m_RecreateBLASes)
		{
			if (mesh->BLAS.IsValid())
			{
				GraphicsBackend::Current()->DeleteBLAS(mesh->BLAS);
				mesh->BLAS = GraphicsBackendBLAS{};
			}

            if (m_PendingBLASes.size() < m_BLASesPerFrameLimit)
                m_PendingBLASes.push_back(mesh);
		}
		else
		{
			GraphicsBackendRaytracingInstanceDescriptor descriptor{};
			descriptor.BLAS = mesh->BLAS;
			descriptor.Transform = renderer->GetModelMatrix();
			descriptor.CastShadows = renderer->CastShadows;

			m_TLASInstances.push_back(descriptor);

			PerInstanceData data{};
			data.VerticesBufferIndex = mesh->GetVertexBufferView().BindlessIndex;
			data.IndicesBufferIndex = mesh->GetIndexBufferView().BindlessIndex;

			GraphicsBackendVertexAttributeDescriptor vertexAttributeDescriptor{};
			if (mesh->GetVertexAttributes().TryGetAttribute(VertexAttributeSemantic::POSITION, vertexAttributeDescriptor))
				data.VertexStride = vertexAttributeDescriptor.Stride;
			if (mesh->GetVertexAttributes().TryGetAttribute(VertexAttributeSemantic::TEXCOORD, vertexAttributeDescriptor))
				data.UVOffset = vertexAttributeDescriptor.Offset;

			data.RTMaterialIndex = GetRTMaterialIndex(renderer->GetMaterial());

			m_PerInstanceData.push_back(data);
		}
	}

	m_RecreateBLASes = false;
}

void RaytracingScene::Update(RenderData& renderData)
{
	Profiler::Marker cpuMarker("RaytracingScene::Update");

	GraphicsBackend::Current()->BeginComputePass("Update Raytracing Scene");
	{
		Profiler::GPUMarker gpuMarker("RaytracingScene::Update");

        for (const std::shared_ptr<Mesh>& mesh : m_PendingBLASes)
        {
			GraphicsBackendBLASDescriptor descriptor{};
			if (!mesh->GetVertexAttributes().TryGetAttribute(VertexAttributeSemantic::POSITION, descriptor.VertexAttributeDescriptor))
				continue;

			descriptor.Geometry = mesh->GetGraphicsBackendGeometry();
			descriptor.VertexCount = mesh->GetVertexCount();
			descriptor.IndexCount = mesh->GetIndexCount();
			descriptor.IndicesDataType = mesh->GetIndicesDataType();

            mesh->BLAS = GraphicsBackend::Current()->CreateBLAS(descriptor, mesh->GetName());
		}

		if (m_TLAS.IsValid())
		{
			GraphicsBackend::Current()->DeleteTLAS(m_TLAS);
			m_TLAS = GraphicsBackendTLAS{};
		}

		if (!m_TLASInstances.empty())
		{
			m_TLAS = GraphicsBackend::Current()->CreateTLAS(m_TLASInstances, "RT_Scene");

			const uint32_t perInstanceDataRequiredSize = sizeof(PerInstanceData) * m_PerInstanceData.size();
			if (!m_PerInstanceDataBuffer || m_PerInstanceDataBuffer->GetSize() < perInstanceDataRequiredSize)
			{
				// Grow with headroom, instances are added a few at a time while BLASes are built
				const uint32_t currentCapacity = m_PerInstanceDataBuffer ? static_cast<uint32_t>(m_PerInstanceDataBuffer->GetSize() / sizeof(PerInstanceData)) : 0;
				const uint32_t capacity = std::max(static_cast<uint32_t>(m_PerInstanceData.size()), currentCapacity * 2);

				GraphicsBackendBufferDescriptor bufferDescriptor{};
				bufferDescriptor.Size = capacity * sizeof(PerInstanceData);
				bufferDescriptor.AllowCPUWrites = true;
				m_PerInstanceDataBuffer = std::make_shared<GraphicsBuffer>(bufferDescriptor, "RT_Scene_PerInstanceData", nullptr);

				// The view must cover the buffer's whole (aligned) size, since that size is what decides when the buffer is recreated:
				// instances past the view's end would read zeroed data, i.e. bindless slot 0 instead of their own vertex and index buffers
				const uint32_t viewElementsCount = static_cast<uint32_t>(m_PerInstanceDataBuffer->GetSize() / sizeof(PerInstanceData));
				GraphicsBackendBufferViewDescriptor bufferViewDescriptor = GraphicsBackendBufferViewDescriptor::Structured(viewElementsCount, sizeof(PerInstanceData), 0, false);
				m_PerInstanceDataBufferView = std::make_shared<GraphicsBufferView>(m_PerInstanceDataBuffer, bufferViewDescriptor, "RT_Scene_PerInstanceDataView");
			}

			GraphicsBackend::Current()->SetBufferData(m_PerInstanceDataBuffer->GetBackendBuffer(), 0, perInstanceDataRequiredSize, m_PerInstanceData.data());
		}

		UploadRTMaterials();
	}
	GraphicsBackend::Current()->EndComputePass();
}

void RaytracingScene::BindResources() const
{
	if (m_TLAS.IsValid())
		GraphicsBackend::Current()->BindTLAS(m_TLAS, GlobalConstants::TLASIndex::RT_SCENE);
	if (m_PerInstanceDataBuffer)
		GraphicsBackend::Current()->BindBuffer(m_PerInstanceDataBufferView->GetBackendBufferView(), GlobalConstants::BufferIndex::RT_PER_INSTANCE_DATA);
	if (m_RTMaterialsBuffer)
		GraphicsBackend::Current()->BindBuffer(m_RTMaterialsBufferView->GetBackendBufferView(), GlobalConstants::BufferIndex::RT_MATERIALS);
	GraphicsBackend::Current()->BindSampler(m_BilinearSampler, GlobalConstants::SamplerIndex::RT_BILINEAR);
}

uint32_t RaytracingScene::GetRTMaterialIndex(const std::shared_ptr<Material>& material)
{
	if (!material)
		return k_DefaultRTMaterialIndex;

	auto it = m_RTMaterialEntries.find(material.get());
	if (it != m_RTMaterialEntries.end() && it->second.Material.lock() == material)
	{
		RTMaterialEntry& entry = it->second;
		if (entry.TexturesVersion != material->GetTexturesVersion())
		{
			entry.TexturesVersion = material->GetTexturesVersion();
			UpdateRTMaterialData(material.get(), entry.Index, false);
		}
		return entry.Index;
	}

	// New material, or a new one allocated at the address of a destroyed one: then reuse its slot
	uint32_t index;
	if (it != m_RTMaterialEntries.end())
		index = it->second.Index;
	else if (!m_FreeRTMaterialIndices.empty())
	{
		index = m_FreeRTMaterialIndices.back();
		m_FreeRTMaterialIndices.pop_back();
	}
	else
	{
		index = static_cast<uint32_t>(m_RTMaterials.size());
		m_RTMaterials.emplace_back();
	}

	RTMaterialEntry& entry = m_RTMaterialEntries[material.get()];
	entry.Material = material;
	entry.Index = index;
	entry.TexturesVersion = material->GetTexturesVersion();

	UpdateRTMaterialData(material.get(), index, true);
	return index;
}

void RaytracingScene::UpdateRTMaterialData(const Material* material, uint32_t index, bool forceUpload)
{
	const TextureView* albedoTextureView = RaytracingSceneLocal::GetAlbedoTextureView(material);
	if (!albedoTextureView)
		albedoTextureView = m_WhiteTextureView.get();

	const uint32_t albedoTextureId = albedoTextureView->GetBackendTextureView().BindlessIndex;

	RTMaterialData& data = m_RTMaterials[index];
	if (forceUpload || data.AlbedoTextureId != albedoTextureId)
	{
		data.AlbedoTextureId = albedoTextureId;
		m_RTMaterialsDirty = true;
	}
}

void RaytracingScene::RemoveExpiredRTMaterials()
{
	for (auto it = m_RTMaterialEntries.begin(); it != m_RTMaterialEntries.end();)
	{
		if (it->second.Material.expired())
		{
			m_FreeRTMaterialIndices.push_back(it->second.Index);
			it = m_RTMaterialEntries.erase(it);
		}
		else
			++it;
	}
}

void RaytracingScene::UploadRTMaterials()
{
	const uint32_t requiredSize = sizeof(RTMaterialData) * m_RTMaterials.size();
	if (!m_RTMaterialsBuffer || m_RTMaterialsBuffer->GetSize() < requiredSize)
	{
		// Grow with headroom, materials are added a few at a time while the scene loads
		const uint32_t currentCapacity = m_RTMaterialsBuffer ? static_cast<uint32_t>(m_RTMaterialsBuffer->GetSize() / sizeof(RTMaterialData)) : 32;
		const uint32_t capacity = std::max(static_cast<uint32_t>(m_RTMaterials.size()), currentCapacity * 2);

		GraphicsBackendBufferDescriptor bufferDescriptor{};
		bufferDescriptor.Size = capacity * sizeof(RTMaterialData);
		bufferDescriptor.AllowCPUWrites = true;
		m_RTMaterialsBuffer = std::make_shared<GraphicsBuffer>(bufferDescriptor, "RT_Scene_Materials", nullptr);

		// Cover the whole aligned size, like the per-instance data view
		const uint32_t viewElementsCount = static_cast<uint32_t>(m_RTMaterialsBuffer->GetSize() / sizeof(RTMaterialData));
		GraphicsBackendBufferViewDescriptor bufferViewDescriptor = GraphicsBackendBufferViewDescriptor::Structured(viewElementsCount, sizeof(RTMaterialData), 0, false);
		m_RTMaterialsBufferView = std::make_shared<GraphicsBufferView>(m_RTMaterialsBuffer, bufferViewDescriptor, "RT_Scene_MaterialsView");

		m_RTMaterialsDirty = true;
	}

	if (!m_RTMaterialsDirty)
		return;

	GraphicsBackend::Current()->SetBufferData(m_RTMaterialsBuffer->GetBackendBuffer(), 0, requiredSize, m_RTMaterials.data());
	m_RTMaterialsDirty = false;
}
