#ifndef RENDER_ENGINE_RAYTRACING_SCENE_H
#define RENDER_ENGINE_RAYTRACING_SCENE_H

#include "graphics/render_data.h"
#include "types/graphics_backend_tlas.h"
#include "types/graphics_backend_raytracing_instance_descriptor.h"
#include "graphics_buffer/graphics_buffer.h"
#include "graphics_buffer/graphics_buffer_view.h"
#include "types/graphics_backend_sampler.h"

class Mesh;
class TextureView;

class RaytracingScene
{
public:
	RaytracingScene();
	~RaytracingScene();

	void Prepare(RenderData& renderData);
	void Update(RenderData& renderData);

	void BindResources() const;

private:
	struct PerInstanceData
	{
		uint32_t VerticesBufferIndex;
		uint32_t IndicesBufferIndex;
		uint32_t VertexStride;
		uint32_t UVOffset;
		uint32_t AlbedoTextureId;
		uint32_t Padding0;
		uint32_t Padding1;
		uint32_t Padding2;
	};
	static_assert(sizeof(PerInstanceData) % 16 == 0, "PerInstanceData must be a multiple of 16 bytes");

	bool m_RecreateBLASes;
    int m_BLASesPerFrameLimit;

	std::vector<std::shared_ptr<Mesh>> m_PendingBLASes;
	std::vector<GraphicsBackendRaytracingInstanceDescriptor> m_TLASInstances;

	std::vector<PerInstanceData> m_PerInstanceData;
	std::shared_ptr<GraphicsBuffer> m_PerInstanceDataBuffer;
	std::shared_ptr<GraphicsBufferView> m_PerInstanceDataBufferView;

	GraphicsBackendTLAS m_TLAS;
	GraphicsBackendSampler m_BilinearSampler;
	std::shared_ptr<TextureView> m_WhiteTextureView;
};

#endif // RENDER_ENGINE_RAYTRACING_SCENE_H
