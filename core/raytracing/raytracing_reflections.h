#ifndef RENDER_ENGINE_RAYTRACING_REFLECTIONS_H
#define RENDER_ENGINE_RAYTRACING_REFLECTIONS_H

#include "file_watcher.h"
#include "graphics/passes/render_pass.h"
#include "texture/texture_resources.h"

#include <vector>

struct RenderData;
class Shader;
class RaytracingScene;
class RaytracingProbes;
class ShadowCasterPass;
class RingBuffer;
class TextureView;

// Traces a ray along the view direction reflected about the G-buffer normal for every pixel, lights the hit like probe tracing does,
// and builds a mip chain of the result, so the deferred light pass can read blurrier mips for rougher surfaces
class RaytracingReflections : public RenderPass
{
public:
    RaytracingReflections(const std::shared_ptr<RaytracingScene>& rtScene, const std::shared_ptr<RaytracingProbes>& raytracingProbes, const std::shared_ptr<ShadowCasterPass>& shadowCasterPass);
    ~RaytracingReflections() override = default;

    void Prepare(RenderData& renderData) override;
    void Execute(const RenderData& renderData) override;

    // Binds the reflections texture for the deferred light pass. Returns false, binding nothing, if there are no reflections this frame
    bool BindResources() const;

private:
    bool m_Enabled;
    bool m_ActiveThisFrame;
    bool m_HasResult;
    int m_MaxMipLevels;
    float m_MaxDistance;
    float m_AlbedoMipLevel;

    TextureResources m_ReflectionsTarget;
    // One read-write view per mip of m_ReflectionsTarget
    std::vector<std::shared_ptr<TextureView>> m_MipRWViews;

    std::shared_ptr<Shader> m_TraceShader;
    std::shared_ptr<Shader> m_DownsampleShader;
    std::shared_ptr<RingBuffer> m_DataBuffer;

    std::shared_ptr<RaytracingScene> m_RaytracingScene;
    std::shared_ptr<RaytracingProbes> m_RaytracingProbes;
    std::shared_ptr<ShadowCasterPass> m_ShadowCasterPass;

    FileWatcher m_FileWatcher;

    void LoadShaders(bool reload);
    void UpdateTextures(uint32_t width, uint32_t height);
    void ClearTextures();
};

#endif //RENDER_ENGINE_RAYTRACING_REFLECTIONS_H
