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

namespace RaytracingSceneLocal
{
	const std::string k_AlbedoTextureName = "_Albedo";

	const TextureView* GetAlbedoTextureView(const std::shared_ptr<Material>& material)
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
	m_BLASesPerFrameLimit(10)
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

			m_TLASInstances.push_back(descriptor);

			PerInstanceData data{};
			data.VerticesBufferIndex = mesh->GetVertexBufferView().BindlessIndex;
			data.IndicesBufferIndex = mesh->GetIndexBufferView().BindlessIndex;

			GraphicsBackendVertexAttributeDescriptor vertexAttributeDescriptor{};
			if (mesh->GetVertexAttributes().TryGetAttribute(VertexAttributeSemantic::POSITION, vertexAttributeDescriptor))
				data.VertexStride = vertexAttributeDescriptor.Stride;
			if (mesh->GetVertexAttributes().TryGetAttribute(VertexAttributeSemantic::TEXCOORD, vertexAttributeDescriptor))
				data.UVOffset = vertexAttributeDescriptor.Offset;

			const TextureView* albedoTextureView = RaytracingSceneLocal::GetAlbedoTextureView(renderer->GetMaterial());
			if (!albedoTextureView)
				albedoTextureView = m_WhiteTextureView.get();
			data.AlbedoTextureId = albedoTextureView->GetBackendTextureView().BindlessIndex;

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
				GraphicsBackendBufferDescriptor bufferDescriptor{};
				bufferDescriptor.Size = perInstanceDataRequiredSize;
				bufferDescriptor.AllowCPUWrites = true;
				m_PerInstanceDataBuffer = std::make_shared<GraphicsBuffer>(bufferDescriptor, "RT_Scene_PerInstanceData", nullptr);

				GraphicsBackendBufferViewDescriptor bufferViewDescriptor = GraphicsBackendBufferViewDescriptor::Structured(m_PerInstanceData.size(), sizeof(PerInstanceData), 0, false);
				m_PerInstanceDataBufferView = std::make_shared<GraphicsBufferView>(m_PerInstanceDataBuffer, bufferViewDescriptor, "RT_Scene_PerInstanceDataView");
			}

			GraphicsBackend::Current()->SetBufferData(m_PerInstanceDataBuffer->GetBackendBuffer(), 0, perInstanceDataRequiredSize, m_PerInstanceData.data());
		}
	}
	GraphicsBackend::Current()->EndComputePass();
}

void RaytracingScene::BindResources() const
{
	if (m_TLAS.IsValid())
		GraphicsBackend::Current()->BindTLAS(m_TLAS, GlobalConstants::TLASIndex::RT_SCENE);
	if (m_PerInstanceDataBuffer)
		GraphicsBackend::Current()->BindBuffer(m_PerInstanceDataBufferView->GetBackendBufferView(), GlobalConstants::BufferIndex::RT_PER_INSTANCE_DATA);
	GraphicsBackend::Current()->BindSampler(m_BilinearSampler, GlobalConstants::SamplerIndex::RT_BILINEAR);
}
