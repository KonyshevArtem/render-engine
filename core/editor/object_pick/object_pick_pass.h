#ifndef RENDER_ENGINE_OBJECT_PICK_PASS_H
#define RENDER_ENGINE_OBJECT_PICK_PASS_H

#if RENDER_ENGINE_EDITOR

#include "graphics/passes/render_pass.h"
#include "matrix4x4/matrix4x4.h"
#include "vector2/vector2.h"
#include "texture/texture_resources.h"
#include "types/graphics_backend_fence.h"
#include "types/graphics_backend_rasterizer_descriptor.h"

#include <memory>
#include <vector>

class Shader;
class RingBuffer;
class GraphicsBuffer;
class GraphicsBufferView;
class DrawableGeometry;

// Editor-only pass that selects the object under the mouse. Runs only on frames with a pick request:
// renders every renderer, one draw each without instancing, into an id texture. A compute shader copies the id under
// the cursor into a buffer, which is copied to a readback buffer and read on the CPU
class ObjectPickPass : public RenderPass
{
public:
    ObjectPickPass();
    ~ObjectPickPass() override;

    // Reads this frame's left button release from Input. Call on the main thread every frame, before Prepare.
    // Ctrl+click toggles the picked object in the selection instead of replacing it, like in the hierarchy
    void UpdatePickRequest();
    bool HasPickRequest() const;

    void Prepare(RenderData& renderData) override;
    void Execute(const RenderData& renderData) override;

    ObjectPickPass(const ObjectPickPass&) = delete;
    ObjectPickPass(ObjectPickPass&&) = delete;

    ObjectPickPass &operator=(const ObjectPickPass&) = delete;
    ObjectPickPass &operator=(ObjectPickPass&&) = delete;

private:
    struct DrawItem
    {
        std::shared_ptr<DrawableGeometry> Geometry;
        // Taken from the object's material, so double-sided objects can be picked from behind
        GraphicsBackendRasterizerDescriptor RasterizerDescriptor;
        Matrix4x4 ModelMatrix;
        uint32_t ObjectId;
    };

    bool m_HasPickRequest = false;
    // In pixels of the rendered image, with the origin at the top-left corner
    Vector2 m_PickPosition;
    bool m_PickAdditive = false;

    std::vector<DrawItem> m_DrawItems;

    std::shared_ptr<Shader> m_Shader;
    std::shared_ptr<Shader> m_CopyShader;
    std::shared_ptr<RingBuffer> m_ConstantsBuffer;
    std::shared_ptr<GraphicsBuffer> m_PickedIdBuffer;
    std::shared_ptr<GraphicsBufferView> m_PickedIdBufferView;
    std::shared_ptr<GraphicsBuffer> m_ReadbackBuffer;
    // The copy to the readback buffer runs on the copy queue and waits for the compute shader on the render queue
    GraphicsBackendFence m_CopyFence;
    TextureResources m_IdTarget;
    TextureResources m_DepthTarget;

    void CheckTargets(uint32_t width, uint32_t height);
    void DrawObjects(const RenderData& renderData);
    bool ReadObjectId(uint32_t width, uint32_t height, uint32_t& outObjectId);
    static void Select(uint32_t objectId, bool additive);
};

#endif // RENDER_ENGINE_EDITOR

#endif //RENDER_ENGINE_OBJECT_PICK_PASS_H
