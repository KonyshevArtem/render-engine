#ifndef RENDER_ENGINE_FINAL_BLIT_PASS_H
#define RENDER_ENGINE_FINAL_BLIT_PASS_H

#include "render_pass.h"
#include "texture/texture_resources.h"

struct RenderData;
class Shader;

class FinalBlitPass : public RenderPass
{
public:
    explicit FinalBlitPass(bool renderToTexture);
    ~FinalBlitPass() override = default;

    void Prepare(RenderData& renderData) override;
    void Execute(const RenderData& renderData) override;

    // When enabled, the final image goes to an offscreen texture instead of the backbuffer
    void SetRenderToTexture(bool renderToTexture);
    const TextureResources& GetTarget() const { return m_Target; }

private:
    std::shared_ptr<Shader> m_BlitShader;

    bool m_RenderToTexture;
    TextureResources m_Target;
};


#endif //RENDER_ENGINE_FINAL_BLIT_PASS_H
