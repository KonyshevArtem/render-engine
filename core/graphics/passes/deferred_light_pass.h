#ifndef RENDER_ENGINE_DEFERRED_LIGHT_PASS_H
#define RENDER_ENGINE_DEFERRED_LIGHT_PASS_H

#include "render_pass.h"
#include "graphics_buffer/graphics_buffer.h"
#include "shader/shader.h"
#include "texture/texture_resources.h"
#include "raytracing/raytracing_probes.h"
#include "raytracing/raytracing_reflections.h"
#include "raytracing/raytracing_diffuse.h"
#include "file_watcher.h"
#include "graphics/passes/shadow_caster_pass.h"

class DeferredLightPass : public RenderPass
{
public:
	DeferredLightPass(std::shared_ptr<RaytracingProbes> raytracingProbes, std::shared_ptr<RaytracingReflections> raytracingReflections, std::shared_ptr<RaytracingDiffuse> raytracingDiffuse, std::shared_ptr<ShadowCasterPass> shadowCasterPass);
	~DeferredLightPass() override = default;

	void Prepare(RenderData& renderData) override;
	void Execute(const RenderData& renderData) override;

private:
	// Indexed by LightShaderVariant flags
	std::shared_ptr<Shader> m_LightShaders[4];
	TextureResources m_CameraColorTarget;
	std::shared_ptr<GraphicsBuffer> m_LightingDataBuffer;

	std::shared_ptr<ShadowCasterPass> m_ShadowCasterPass;
	std::shared_ptr<RaytracingProbes> m_RaytracingProbes;
	std::shared_ptr<RaytracingReflections> m_RaytracingReflections;
	std::shared_ptr<RaytracingDiffuse> m_RaytracingDiffuse;

	FileWatcher m_FileWatcher;

	void LoadShaders(bool reload);
};

#endif