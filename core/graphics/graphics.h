#ifndef RENDER_ENGINE_GRAPHICS_H
#define RENDER_ENGINE_GRAPHICS_H

#include <memory>
#include <string>
#include <vector>

struct Matrix4x4;
class TextureView;

namespace Graphics
{
    void Init();
    void Shutdown();
    void Prepare(int width, int height);
    void Render();
    void SetCameraData(const Matrix4x4& viewMatrix, const Matrix4x4& projectionMatrix, float nearPlane, float farPlane);
    int GetScreenWidth();
    int GetScreenHeight();
    Matrix4x4 GetGPUProjectionMatrix(const Matrix4x4& projectionMatrix);

    bool IsPrepareSynchronous();

    // Renders the final image into an offscreen texture instead of the backbuffer, e.g. to show it in an editor window
    void SetRenderToTexture(bool renderToTexture);
    // The texture the last frame was rendered into, or null when rendering to the backbuffer
    std::shared_ptr<TextureView> GetFinalTextureView();
}; // namespace Graphics

#endif //RENDER_ENGINE_GRAPHICS_H
