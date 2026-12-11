#ifndef RENDER_ENGINE_RAYTRACING_PROBES_H
#define RENDER_ENGINE_RAYTRACING_PROBES_H

#include "file_watcher.h"
#include "vector2/vector2.h"
#include "vector3/vector3.h"
#include "graphics/passes/render_pass.h"
#include "texture/texture_resources.h"

#include <vector>

struct RenderData;
class Shader;
class RaytracingScene;
class GraphicsBuffer;
class GraphicsBufferView;
class Mesh;

class RaytracingProbes : public RenderPass
{
public:
    RaytracingProbes(const std::shared_ptr<RaytracingScene>& rtScene);
    ~RaytracingProbes() override = default;

    void Prepare(RenderData& renderData) override;
    void Execute(const RenderData& renderData) override;
	void ExecuteDebug(const RenderData& renderData);

	void BindResources() const;

private:
    static constexpr uint32_t k_CascadesCount = 2;

    struct ProbeCascadeData
    {
        Vector3 GridCenter;
        float Spacing;

        Vector3I GridOffset;
        uint32_t ProbeIndexOffset;
    };

    struct ProbesData
    {
        Vector3I GridSize;
        uint32_t ProbesPerCascade;

        uint32_t ProbesPerRow;
        uint32_t ProbeCount;
        uint32_t CascadesCount;
        uint32_t ProbeLightSize;

        uint32_t ProbesUpdatePerFrame;
        uint32_t ProbeLightPaddedSize;
		Vector2 InvProbeAtlasSize;

        uint32_t BlueNoiseSize;
        uint32_t Padding0;
        uint32_t Padding1;
        uint32_t Padding2;

        ProbeCascadeData Cascades[k_CascadesCount];
	};

    bool m_RaytracingProbesEnabled;
    bool m_DebugDrawProbes;
    bool m_DebugDrawCascadeProbes[k_CascadesCount];
    bool m_DebugDrawProbeGI;

	float m_ProbeSpacing[k_CascadesCount];
	Vector3I m_ProbesGridSize;
    Vector3I m_ProbesGridOffset[k_CascadesCount];
    uint32_t m_ProbesPerUpdate;
    uint32_t m_NextUpdateProbeIndex;
    uint32_t m_ProbeLightSize;
    uint32_t m_ProbeLightPadding;
    
    std::vector<uint32_t> m_UpdateProbeIndices;
    std::vector<bool> m_IsProbeQueuedForUpdate;

    std::shared_ptr<Shader> m_ProbeTraceShader;
    std::shared_ptr<Shader> m_ProbeIntegrateShader;
    std::shared_ptr<Shader> m_ProbeAddBorderShader;
    std::shared_ptr<Shader> m_DebugDrawProbesShader;
    std::shared_ptr<Shader> m_DebugDrawProbeGIShader;

    std::shared_ptr<Mesh> m_SphereMesh;
    std::shared_ptr<RaytracingScene> m_RaytracingScene;
	std::shared_ptr<GraphicsBuffer> m_ProbesDataBuffer;
	std::shared_ptr<GraphicsBuffer> m_ProbesDebugDataBuffer;
	std::shared_ptr<GraphicsBuffer> m_UpdateProbeIndicesBuffer;
	std::shared_ptr<GraphicsBufferView> m_UpdateProbeIndicesBufferView;

    TextureResources m_ProbeTempLightAtlas;
    TextureResources m_ProbeTempDepthAtlas;
    TextureResources m_ProbeLightAtlas;
    TextureResources m_ProbeDepthAtlas;
    TextureResources m_DebugProbeGITarget;
    TextureResources m_BlueNoiseTexture;

    FileWatcher m_FileWatcher;

    void LoadShaders(bool reload);
	void UpdateProbesData() const;
	uint32_t GetProbesPerCascade() const;
	void CollectUpdateProbeIndices(const Vector3I* prevGridOffsets);
	void CollectMovedProbeIndices(uint32_t cascade, const Vector3I& prevGridOffset, uint32_t updateCount);
	void UploadUpdateProbeIndices();
	void UpdateTextureResources(TextureResources& textureResources, TextureType type, uint32_t width, uint32_t height, uint32_t depth, TextureInternalFormat format, const std::string& name) const;
    void ClearTextureResources();
};

#endif