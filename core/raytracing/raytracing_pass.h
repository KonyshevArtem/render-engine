#ifndef RENDER_ENGINE_RAYTRACING_PASS_H
#define RENDER_ENGINE_RAYTRACING_PASS_H

#include "file_watcher.h"
#include "graphics/passes/render_pass.h"
#include "texture/texture_resources.h"
#include "matrix4x4/matrix4x4.h"

#include <random>

struct RenderData;
class Shader;
class RaytracingScene;
class Texture;
class GraphicsBuffer;
class RingBuffer;

class RaytracingPass : public RenderPass
{
public:
    RaytracingPass(const std::shared_ptr<RaytracingScene>& rtScene);
    ~RaytracingPass() override = default;

    void Prepare(RenderData& renderData) override;
    void Execute(const RenderData& renderData) override;

    void ExecuteRaytracedShadows(const RenderData& renderData);
    void ExecutePrimaryRaysDebug(const RenderData& renderData);

private:
    std::shared_ptr<Shader> m_PrimaryRaysDebugShader;
    std::shared_ptr<GraphicsBuffer> m_PrimaryRaysDebugDataBuffer;
    bool m_PrimaryRaysDebugEnabled;
    bool m_PrimaryRaysDebugInstancesEnabled;
    bool m_PrimaryRaysDebugUVEnabled;

    TextureResources m_RaytracedShadowsTarget;
    std::shared_ptr<Shader> m_RaytracedShadowsShaders[2];
    std::shared_ptr<GraphicsBuffer> m_RaytracedShadowsDataBuffer;
    bool m_RaytracedShadowsEnabled;
    bool m_RaytracedSoftShadowsEnabled;
    int m_RaytracedShadowsSamplesCount = 1;

    // Denoising: temporal accumulation followed by a-trous spatial filter iterations
    TextureResources m_ShadowsHistory[2];   // Ping-pong, RGBA16F: shadow, second moment, history length
    TextureResources m_ShadowsDenoised[2];  // Ping-pong, RG16F: shadow, variance
    std::shared_ptr<Shader> m_ShadowsDenoiseTemporalShader;
    std::shared_ptr<Shader> m_ShadowsDenoiseSpatialShader;
    std::shared_ptr<RingBuffer> m_ShadowsDenoiseDataBuffer;
    Matrix4x4 m_PrevViewProjMatrix;
    Matrix4x4 m_PrevInvViewProjMatrix;
    uint32_t m_ShadowsHistoryIndex;
    bool m_ShadowsHistoryValid;
    bool m_ShadowsDenoiseEnabled;
    int m_ShadowsDenoiseSpatialIterations = 1;
    int m_ShadowsDenoiseMaxHistory = 32;

    std::shared_ptr<RaytracingScene> m_RaytracingScene;
    TextureResources m_BlueNoiseTexture;

	FileWatcher m_FileWatcher;
    std::mt19937 m_Rng;

    void LoadShaders(bool reload);
    void UpdateShadowsDenoiseTextures(uint32_t width, uint32_t height);
    void ClearShadowsDenoiseTextures();
    // Returns the denoised shadow mask, or nullptr if denoising could not run
    std::shared_ptr<TextureView> ExecuteShadowsDenoise(const RenderData& renderData);
};


#endif //RENDER_ENGINE_RAYTRACING_PASS_H
