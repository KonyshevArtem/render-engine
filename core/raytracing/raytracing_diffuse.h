#ifndef RENDER_ENGINE_RAYTRACING_DIFFUSE_H
#define RENDER_ENGINE_RAYTRACING_DIFFUSE_H

#include "file_watcher.h"
#include "graphics/passes/render_pass.h"
#include "texture/texture_resources.h"

#include <random>

struct RenderData;
class Shader;
class RaytracingScene;
class RaytracingProbes;
class ShadowCasterPass;
class RingBuffer;
class TextureView;
class RaytracingDenoiser;

// Traces one short ray per pixel in a cosine-weighted random direction in the hemisphere around the G-buffer normal.
// A hit is lit like probe tracing does, a miss samples the probes at the ray's end. The noisy result is denoised,
// and the deferred light pass uses it as indirect diffuse lighting in place of the probes
class RaytracingDiffuse : public RenderPass
{
public:
    RaytracingDiffuse(const std::shared_ptr<RaytracingScene>& rtScene, const std::shared_ptr<RaytracingProbes>& raytracingProbes, const std::shared_ptr<ShadowCasterPass>& shadowCasterPass);
    ~RaytracingDiffuse() override;

    void Prepare(RenderData& renderData) override;
    void Execute(const RenderData& renderData) override;

    // Binds the diffuse lighting texture for the deferred light pass. Returns false, binding nothing, if there is none this frame
    bool BindResources() const;

private:
    bool m_Enabled;
    bool m_ActiveThisFrame;
    float m_MaxDistance;
    float m_AlbedoMipLevel;

    // RGBA16F: incoming radiance, coverage
    TextureResources m_TraceTarget;
    // What the deferred light pass reads this frame, nullptr if nothing was traced
    std::shared_ptr<TextureView> m_Result;

    std::shared_ptr<Shader> m_TraceShader;
    std::shared_ptr<RingBuffer> m_DataBuffer;
    TextureResources m_BlueNoiseTexture;
    std::unique_ptr<RaytracingDenoiser> m_Denoiser;

    std::shared_ptr<RaytracingScene> m_RaytracingScene;
    std::shared_ptr<RaytracingProbes> m_RaytracingProbes;
    std::shared_ptr<ShadowCasterPass> m_ShadowCasterPass;

    FileWatcher m_FileWatcher;
    std::mt19937 m_Rng;

    void LoadShaders(bool reload);
    void UpdateTextures(uint32_t width, uint32_t height);
    void ClearTextures();
};

#endif //RENDER_ENGINE_RAYTRACING_DIFFUSE_H
