#ifndef RENDER_ENGINE_RAYTRACING_REFLECTIONS_H
#define RENDER_ENGINE_RAYTRACING_REFLECTIONS_H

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

// Traces one ray per pixel in a random direction inside a cone around the view direction reflected about the G-buffer normal.
// The cone's base grows with surface roughness. The hit is lit like probe tracing does, and the noisy result is denoised
// by temporal accumulation and an edge-aware spatial filter, both stronger on rougher surfaces
class RaytracingReflections : public RenderPass
{
public:
    RaytracingReflections(const std::shared_ptr<RaytracingScene>& rtScene, const std::shared_ptr<RaytracingProbes>& raytracingProbes, const std::shared_ptr<ShadowCasterPass>& shadowCasterPass);
    ~RaytracingReflections() override;

    void Prepare(RenderData& renderData) override;
    void Execute(const RenderData& renderData) override;

    // Binds the reflections texture for the deferred light pass. Returns false, binding nothing, if there are no reflections this frame
    bool BindResources() const;

private:
    bool m_Enabled;
    bool m_ActiveThisFrame;
    float m_MaxDistance;
    // Mips of the hit albedo for reflecting surfaces of roughness 0 and 1
    float m_AlbedoMinMip;
    float m_AlbedoMaxMip;
    float m_ConeScale;

    // One noisy sample per pixel, RGBA16F: reflection, coverage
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

#endif //RENDER_ENGINE_RAYTRACING_REFLECTIONS_H
