#include "ui_render_pass.h"
#include "shader/shader.h"
#include "ui/ui_manager.h"
#include "ui/ui_image.h"
#include "ui/ui_text.h"
#include "graphics_buffer/ring_buffer.h"
#include "vector4/vector4.h"
#include "graphics/graphics.h"
#include "graphics_backend_api.h"
#include "ui_mask_stencil.h"
#include "texture/texture.h"
#include "mesh/mesh.h"
#include "editor/gizmos/gizmos.h"
#include "editor/profiler/profiler.h"
#include "graphics/render_data.h"
#include "types/graphics_backend_render_target_descriptor.h"
#include "types/graphics_backend_texture_descriptor.h"
#include "resources/resources.h"

namespace UIRenderPass_Local
{
    Vector4 GetOffsetScale(Vector2 position, Vector2 size)
    {
        const Vector2& referenceSize = UIManager::GetReferenceSize();
        return Vector4(position.x / referenceSize.x, position.y / referenceSize.y, size.x / referenceSize.x, size.y / referenceSize.y);
    }
}

UIRenderPass::UIRenderPass() :
    RenderPass()
{
    m_ImageShader = Resources::LoadShader("core_resources/shaders/ui/image", {});
    m_TextShader = Resources::LoadShader("core_resources/shaders/ui/text", {});
    m_MaskStencilShader = Resources::LoadShader("core_resources/shaders/ui/maskStencil", {});

    GraphicsBackendBufferDescriptor bufferDescriptor{};
    bufferDescriptor.AllowCPUWrites = true;
    bufferDescriptor.Size = 1024;
    m_UIDataBuffer = std::make_shared<RingBuffer>(bufferDescriptor, "UI Data");
}

void UIRenderPass::Prepare(RenderData& renderData)
{
    Profiler::Marker _("UIRenderPass::Prepare");

    for (UIElement* element : UIManager::GetElements())
    {
        if (UIText* text = dynamic_cast<UIText*>(element))
            text->PrepareFont();
    }

    const int width = renderData.Viewport.x;
    const int height = renderData.Viewport.y;

    if (!m_StencilTarget.Texture || m_StencilTarget.Texture->GetWidth() != width || m_StencilTarget.Texture->GetHeight() != height)
    {
        const TextureInternalFormat format = GraphicsBackend::Current()->GetName() == GraphicsBackendName::METAL ? TextureInternalFormat::DEPTH_32_STENCIL_8 : TextureInternalFormat::DEPTH_24_STENCIL_8;

        GraphicsBackendTextureDescriptor descriptor{};
        descriptor.Type = TextureType::TEXTURE_2D;
        descriptor.Format = format;
        descriptor.Width = width;
        descriptor.Height = height;
        descriptor.Linear = true;
        descriptor.RenderTarget = true;

        m_StencilTarget.Texture = std::make_shared<Texture>(descriptor, "UIStencilRT");
    }

    for (UIElement* element : UIManager::GetElements())
    {
        if (UIText* text = dynamic_cast<UIText*>(element))
            text->PrepareMesh();

#if RENDER_ENGINE_EDITOR
        Vector4 offsetScale = UIRenderPass_Local::GetOffsetScale(element->GetGlobalPosition(), element->Size);
        Vector2 position = Vector2(offsetScale.x * width, offsetScale.y * height);
        Vector2 size = Vector2(offsetScale.z * width, offsetScale.w * height);
        Gizmos::DrawRect(position, position + size);
#endif
    }
}

void UIRenderPass::Execute(const RenderData& renderData)
{
    Profiler::Marker cpuMarker("UIRenderPass::Execute");

    struct UIData
    {
        Vector4 OffsetScale;
        Vector4 Color;
    };

    const std::shared_ptr<Mesh> quadMesh = Mesh::GetQuadMesh();

    const GraphicsBackendRenderTargetDescriptor colorDescriptor{ .Attachment = FramebufferAttachment::COLOR_ATTACHMENT0, .Texture = renderData.PostProcessedTarget.Texture->GetBackendTexture(), .LoadAction = LoadAction::LOAD };
    const GraphicsBackendRenderTargetDescriptor depthDescriptor{ .Attachment = FramebufferAttachment::DEPTH_STENCIL_ATTACHMENT, .Texture = m_StencilTarget.Texture->GetBackendTexture(), .LoadAction = LoadAction::CLEAR, .StoreAction = StoreAction::DONT_CARE };

    GraphicsBackend::Current()->AttachRenderTarget(colorDescriptor);
    GraphicsBackend::Current()->AttachRenderTarget(depthDescriptor);

    GraphicsBackend::Current()->BeginRenderPass("UI Pass");
    {
        Profiler::GPUMarker gpuMarker("UIRenderPass::Execute");

        uint8_t maskStencilDepth = 0;

        for (UIElement* element : UIManager::GetElements())
        {
            if (const UIImage* image = dynamic_cast<UIImage*>(element))
            {
                if (!m_ImageShader || !m_ImageShader->IsValid())
					continue;

                UIData data;
                data.OffsetScale = UIRenderPass_Local::GetOffsetScale(image->GetGlobalPosition(), image->Size);
                data.Color = image->Color;
                const uint64_t offset = m_UIDataBuffer->SetData(&data, 0, sizeof(data));

                GraphicsBackend::Current()->BindConstantBuffer(m_UIDataBuffer->GetBackendBuffer(), 0, offset, sizeof(data));
                GraphicsBackend::Current()->BindTextureSampler(image->Image.View->GetBackendTextureView(), image->Image.Texture->GetBackendSampler(), 0);

                GraphicsBackend::Current()->SetBlendState(GraphicsBackendBlendDescriptor::AlphaBlending());
                GraphicsBackend::Current()->SetRasterizerState(GraphicsBackendRasterizerDescriptor::NoCull());
                GraphicsBackend::Current()->SetDepthState(GraphicsBackendDepthDescriptor::AlwaysPassNoWrite());
                GraphicsBackend::Current()->UseProgram(m_ImageShader->GetProgram(quadMesh));
                GraphicsBackend::Current()->DrawElements(quadMesh->GetGraphicsBackendGeometry(), quadMesh->GetPrimitiveType(), quadMesh->GetElementsCount(), quadMesh->GetIndicesDataType());
            }

            if (const UIText* text = dynamic_cast<UIText*>(element))
            {
                const std::shared_ptr<Mesh> textMesh = text->GetMesh();
                const std::shared_ptr<TextureView> fontAtlasView = text->GetFontAtlas();
                if (!textMesh || !fontAtlasView || !m_TextShader || !m_TextShader->IsValid())
                    continue;

                UIData data;
                data.OffsetScale = UIRenderPass_Local::GetOffsetScale(text->GetGlobalPosition(), Vector2(1, 1));
                data.Color = text->Color;
                const uint64_t offset = m_UIDataBuffer->SetData(&data, 0, sizeof(data));

                GraphicsBackend::Current()->BindConstantBuffer(m_UIDataBuffer->GetBackendBuffer(), 0, offset, sizeof(data));
                GraphicsBackend::Current()->BindTextureSampler(fontAtlasView->GetBackendTextureView(), fontAtlasView->GetTexture()->GetBackendSampler(), 0);

                GraphicsBackend::Current()->SetBlendState(GraphicsBackendBlendDescriptor::AlphaBlending());
                GraphicsBackend::Current()->SetRasterizerState(GraphicsBackendRasterizerDescriptor::NoCull());
                GraphicsBackend::Current()->SetDepthState(GraphicsBackendDepthDescriptor::AlwaysPassNoWrite());
                GraphicsBackend::Current()->UseProgram(m_TextShader->GetProgram(textMesh));
                GraphicsBackend::Current()->DrawElements(textMesh->GetGraphicsBackendGeometry(), textMesh->GetPrimitiveType(), textMesh->GetElementsCount(), textMesh->GetIndicesDataType());
            }

            if (const UIMaskStencil* maskStencil = dynamic_cast<UIMaskStencil*>(element))
            {
				if (!m_MaskStencilShader || !m_MaskStencilShader->IsValid())
					continue;

                Vector2 position = maskStencil->GetGlobalPosition();
                Vector2 size = maskStencil->Size;

                if (!maskStencil->Open)
                {
                    position.x += size.x;
                    size.x *= -1;
                }

                Vector4 offsetScale = UIRenderPass_Local::GetOffsetScale(position, size);
                const uint64_t offset = m_UIDataBuffer->SetData(&offsetScale, 0, sizeof(offsetScale));

                GraphicsBackend::Current()->BindConstantBuffer(m_UIDataBuffer->GetBackendBuffer(), 0, offset, sizeof(offsetScale));

                GraphicsBackendStencilDescriptor stencilDescriptor{};
                stencilDescriptor.Enabled = true;
                stencilDescriptor.FrontFaceOpDescriptor.ComparisonFunction = ComparisonFunction::ALWAYS;
                stencilDescriptor.FrontFaceOpDescriptor.PassOp = StencilOperation::INCREMENT_SATURATE;
                stencilDescriptor.BackFaceOpDescriptor.ComparisonFunction = ComparisonFunction::ALWAYS;
                stencilDescriptor.BackFaceOpDescriptor.PassOp = StencilOperation::DECREMENT_SATURATE;

                GraphicsBackend::Current()->SetStencilState(stencilDescriptor);

                GraphicsBackend::Current()->SetBlendState(GraphicsBackendBlendDescriptor::NoColorWrite());
                GraphicsBackend::Current()->SetRasterizerState(GraphicsBackendRasterizerDescriptor::NoCull());
                GraphicsBackend::Current()->SetDepthState(GraphicsBackendDepthDescriptor::AlwaysPassNoWrite());
                GraphicsBackend::Current()->UseProgram(m_MaskStencilShader->GetProgram(quadMesh));
                GraphicsBackend::Current()->DrawElements(quadMesh->GetGraphicsBackendGeometry(), quadMesh->GetPrimitiveType(), quadMesh->GetElementsCount(), quadMesh->GetIndicesDataType());

                if (maskStencil->Open)
                    ++maskStencilDepth;
                else
                    --maskStencilDepth;

                stencilDescriptor = {};
                if (maskStencilDepth > 0)
                {
                    stencilDescriptor.Enabled = true;
                    stencilDescriptor.FrontFaceOpDescriptor.ComparisonFunction = ComparisonFunction::EQUAL;
                    GraphicsBackend::Current()->SetStencilValue(maskStencilDepth);
                }

                GraphicsBackend::Current()->SetStencilState(stencilDescriptor);
            }
        }
    }

    GraphicsBackend::Current()->EndRenderPass();
}
