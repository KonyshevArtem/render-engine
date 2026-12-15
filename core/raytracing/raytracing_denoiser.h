#ifndef RENDER_ENGINE_RAYTRACING_DENOISER_H
#define RENDER_ENGINE_RAYTRACING_DENOISER_H

#include "file_watcher.h"
#include "texture/texture_resources.h"
#include "matrix4x4/matrix4x4.h"

#include <memory>
#include <string>

struct RenderData;
class Shader;
class RingBuffer;
class TextureView;

// Denoises one-sample-per-pixel raytraced lighting: temporal accumulation followed by edge-aware a-trous filter iterations.
// Both get stronger on rougher surfaces; diffuse lighting is denoised like roughness 1.
// The input is RGBA: lighting, and alpha 1 where a ray was traced, 0 for sky pixels
class RaytracingDenoiser
{
public:
    struct Settings
    {
        bool Diffuse = false;
        int SpatialIterations = 3;
        // Blur radius in pixels for roughness 1
        float BlurRadius = 16.0f;
        int MaxHistory = 16;
        // Surfaces at least this rough accumulate MaxHistory frames
        float FullHistoryRoughness = 0.3f;
    };

    // name is used in console commands (Raytracing.<name>.Denoise...) and texture names
    RaytracingDenoiser(const std::string& name, const Settings& settings);

    // Creates the textures while denoising is enabled, otherwise releases them
    void Prepare(uint32_t width, uint32_t height);
    // Releases the textures
    void Clear();
    // Drops the accumulated history, for frames where the denoiser did not run
    void InvalidateHistory();

    // Returns the denoised lighting, or nullptr if denoising is disabled or could not run
    std::shared_ptr<TextureView> Execute(const RenderData& renderData, const TextureResources& noisyInput);

private:
    std::string m_Name;
    // The profiler keeps the marker name pointer, so the string lives as long as the denoiser
    std::string m_PassName;
    bool m_Enabled;
    Settings m_Settings;

    // Ping-pong, RGBA16F: accumulated lighting, history length
    TextureResources m_History[2];
    // Ping-pong, RGBA16F: lighting, coverage
    TextureResources m_Denoised[2];

    Matrix4x4 m_PrevViewProjMatrix;
    Matrix4x4 m_PrevInvViewProjMatrix;
    uint32_t m_HistoryIndex;
    bool m_HistoryValid;

    std::shared_ptr<Shader> m_TemporalShader;
    std::shared_ptr<Shader> m_SpatialShader;
    std::shared_ptr<RingBuffer> m_DataBuffer;

    FileWatcher m_FileWatcher;

    void LoadShaders(bool reload);
};

#endif //RENDER_ENGINE_RAYTRACING_DENOISER_H
