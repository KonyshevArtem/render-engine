#ifndef RENDER_ENGINE_BILLBOARD_RENDERER_H
#define RENDER_ENGINE_BILLBOARD_RENDERER_H

#include "bounds/bounds.h"
#include "renderer.h"

class Texture;
class Mesh;

class BillboardRenderer: public Renderer
{
public:
    DECLARE_COMPONENT_CONSTRUCTORS(BillboardRenderer)

    BillboardRenderer(const std::shared_ptr<Texture>& texture, float size, const std::string& name);
    ~BillboardRenderer() override = default;

    Bounds GetAABB() const override;
    std::shared_ptr<DrawableGeometry> GetGeometry() override;
    void SetRenderQueue(int _renderQueue);
    void SetSize(float _size);
    void SetTexture(const std::shared_ptr<Texture>& texture);

#if RENDER_ENGINE_EDITOR
    void DrawInspector(InspectorFields& fields) override;
#endif

    BillboardRenderer(const BillboardRenderer &) = delete;
    BillboardRenderer(BillboardRenderer &&)      = delete;

    BillboardRenderer &operator=(const BillboardRenderer &) = delete;
    BillboardRenderer &operator=(BillboardRenderer &&) = delete;

private:
    BillboardRenderer() = default;

    float m_Aspect;
    float m_Size = 1;
    // Path the texture was loaded from. Empty if it wasn't loaded from a file
    std::string m_TexturePath;
    Bounds m_Bounds;
};

#endif //RENDER_ENGINE_BILLBOARD_RENDERER_H
