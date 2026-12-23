#if RENDER_ENGINE_EDITOR

#include "object_pick_pass.h"
#include "editor/gizmos/gizmos.h"
#include "editor/gizmos/selection_axes.h"
#include "editor/hierarchy.h"
#include "editor/profiler/profiler.h"
#include "graphics/graphics.h"
#include "graphics/render_data.h"
#include "graphics_backend_api.h"
#include "graphics_buffer/graphics_buffer.h"
#include "graphics_buffer/graphics_buffer_view.h"
#include "graphics_buffer/ring_buffer.h"
#include "culling/frustum.h"
#include "drawable_geometry/drawable_geometry.h"
#include "gameObject/gameObject.h"
#include "input/input.h"
#include "material/material.h"
#include "renderer/renderer.h"
#include "resources/resources.h"
#include "scene/scene.h"
#include "shader/shader.h"
#include "texture/texture.h"
#include "enums/framebuffer_attachment.h"
#include "enums/load_action.h"
#include "enums/store_action.h"
#include "types/graphics_backend_buffer_descriptor.h"
#include "types/graphics_backend_buffer_view_descriptor.h"
#include "types/graphics_backend_render_target_descriptor.h"
#include "types/graphics_backend_texture_descriptor.h"
#include "debug.h"

namespace ObjectPickPassLocal
{
    // Mouse movement in pixels that turns a click into a drag
    constexpr float k_MinDragDistance = 3;

    // Cleared value of the id target. Object ids and axes are shifted by one, so 0 is never a valid id
    constexpr uint32_t k_NoObjectId = 0;

    constexpr TextureInternalFormat k_IdFormat = TextureInternalFormat::R32UI;

    // Keep in sync with ObjectIdData in core_resources/shaders/editor/object_id.hlsl
    struct ObjectIdData
    {
        Matrix4x4 ModelMatrix;

        uint32_t ObjectId;
        uint32_t Padding0[3];
    };

    // Keep in sync with ObjectPickCopyData in core_resources/shaders/editor/object_pick_copy.hlsl
    struct ObjectPickCopyData
    {
        uint32_t PickPosition[2];
        uint32_t TextureSize[2];
    };

    TextureResources CreateTarget(uint32_t width, uint32_t height, TextureInternalFormat format, const std::string& name)
    {
        GraphicsBackendTextureDescriptor descriptor{};
        descriptor.Type = TextureType::TEXTURE_2D;
        descriptor.Width = width;
        descriptor.Height = height;
        descriptor.Format = format;
        descriptor.Linear = true;
        descriptor.RenderTarget = true;

        GraphicsBackendTextureViewDescriptor viewDescriptor{};
        viewDescriptor.Format = format;

        TextureResources resources;
        resources.Texture = std::make_shared<Texture>(descriptor, name);
        resources.View = std::make_shared<TextureView>(resources.Texture, viewDescriptor, name + "_View");
        return resources;
    }

    std::shared_ptr<DrawableGeometry> GetHandleGeometry(SelectionAxes::Mode mode)
    {
        switch (mode)
        {
            case SelectionAxes::Mode::POSITION:
                return Gizmos::GetArrowGeometry();
            case SelectionAxes::Mode::ROTATION:
                return Gizmos::GetDiskGeometry();
            case SelectionAxes::Mode::SCALE:
                return Gizmos::GetArrowCubeGeometry();
        }

        return nullptr;
    }
}

ObjectPickPass::ObjectPickPass() :
    RenderPass(),
    m_CopyFence(GraphicsBackend::Current()->CreateFence(FenceType::RENDER_TO_COPY, "Before Object Pick Readback Copy"))
{
    m_Shader = Resources::LoadShader("core_resources/shaders/editor/object_id", {});
    m_CopyShader = Resources::LoadShader("core_resources/shaders/editor/object_pick_copy", {});

    GraphicsBackendBufferDescriptor constantsDescriptor{};
    constantsDescriptor.AllowCPUWrites = true;
    constantsDescriptor.Size = 256 * sizeof(ObjectPickPassLocal::ObjectIdData);
    m_ConstantsBuffer = std::make_shared<RingBuffer>(constantsDescriptor, "ObjectPick/Constants");

    GraphicsBackendBufferDescriptor pickedIdDescriptor{};
    pickedIdDescriptor.AllowGPUWrites = true;
    pickedIdDescriptor.Size = sizeof(uint32_t);
    m_PickedIdBuffer = std::make_shared<GraphicsBuffer>(pickedIdDescriptor, "ObjectPick/PickedId");

    const GraphicsBackendBufferViewDescriptor pickedIdViewDescriptor = GraphicsBackendBufferViewDescriptor::Structured(1, sizeof(uint32_t), 0, true);
    m_PickedIdBufferView = std::make_shared<GraphicsBufferView>(m_PickedIdBuffer, pickedIdViewDescriptor, "ObjectPick/PickedIdView");

    GraphicsBackendBufferDescriptor readbackDescriptor{};
    readbackDescriptor.AllowCPUReads = true;
    readbackDescriptor.Size = sizeof(uint32_t);
    m_ReadbackBuffer = std::make_shared<GraphicsBuffer>(readbackDescriptor, "ObjectPick/Readback");
}

ObjectPickPass::~ObjectPickPass()
{
    GraphicsBackend::Current()->DeleteFence(m_CopyFence);
}

void ObjectPickPass::Update(const RenderData& renderData)
{
    m_PickRequest = PickRequest::NONE;

    if (renderData.Viewport.x == 0 || renderData.Viewport.y == 0)
        return;

    // A release reaches Input only if its press did, so presses on editor windows don't pick or drag.
    // The mouse position is already mapped to the rendered image
    const bool isDown = Input::GetMouseButtonDown(Input::MouseButton::LEFT);
    const bool isUp = Input::GetMouseButtonUp(Input::MouseButton::LEFT);
    const bool isHeld = Input::GetMouseButton(Input::MouseButton::LEFT);
    const Vector2 mousePosition = Input::GetMousePosition();

    // The button is neither held nor released if Input was cleared, for example because an editor window got focus
    if (m_IsPressed && (isHeld || isUp))
    {
        m_HasMoved |= (mousePosition - m_PressPosition).Length() >= ObjectPickPassLocal::k_MinDragDistance;
        if (m_HasMoved && m_DragAxis >= 0)
            m_SelectionDrag.Update(renderData, mousePosition, m_DragAxis);
    }

    if (isUp && !m_HasMoved)
    {
        m_PickRequest = PickRequest::OBJECTS;
        m_PickPosition = mousePosition;
        m_PickAdditive = Input::GetSpecialKey(Input::SpecialKey::LEFT_CTRL) || Input::GetSpecialKey(Input::SpecialKey::RIGHT_CTRL);
    }

    if (isUp || !isHeld)
    {
        m_IsPressed = false;
        m_HasMoved = false;
        m_DragAxis = -1;
        m_SelectionDrag.End();
    }

    if (isDown && isHeld)
    {
        m_IsPressed = true;
        m_PressPosition = mousePosition;

        // There are no handles without a selection. A click that ended this frame goes first
        if (m_PickRequest == PickRequest::NONE && m_SelectionDrag.Begin(renderData, mousePosition))
        {
            m_PickRequest = PickRequest::AXES;
            m_PickPosition = mousePosition;
        }
    }
}

bool ObjectPickPass::HasPickRequest() const
{
    return m_PickRequest != PickRequest::NONE;
}

void ObjectPickPass::Prepare(RenderData& renderData)
{
    Profiler::Marker marker("ObjectPickPass::Prepare");

    m_DrawItems.clear();
    if (m_PickRequest == PickRequest::AXES)
        PrepareAxes(renderData);
    else if (m_PickRequest == PickRequest::OBJECTS)
        PrepareObjects(renderData);
}

void ObjectPickPass::PrepareAxes(const RenderData& renderData)
{
    const SelectionAxes::Mode mode = SelectionAxes::GetMode();
    const std::shared_ptr<DrawableGeometry> geometry = ObjectPickPassLocal::GetHandleGeometry(mode);
    if (!geometry)
        return;

    // Handles are drawn on top of the scene, so nothing else can cover them
    for (const SelectionAxes::Handle& handle : SelectionAxes::GetHandles(renderData))
    {
        DrawItem item;
        item.Geometry = geometry;
        item.DepthDescriptor = GraphicsBackendDepthDescriptor::AlwaysPassNoWrite();
        item.ModelMatrix = mode == SelectionAxes::Mode::ROTATION ?
            Gizmos::GetDiskMatrix(handle.Position, handle.Direction, handle.Size) :
            Gizmos::GetArrowMatrix(handle.Position, handle.Direction, handle.Size);
        item.ObjectId = static_cast<uint32_t>(handle.Axis) + 1;
        m_DrawItems.push_back(std::move(item));
    }
}

void ObjectPickPass::PrepareObjects(const RenderData& renderData)
{
    const Frustum frustum(renderData.ProjectionMatrix * renderData.ViewMatrix);

    m_DrawItems.reserve(renderData.Renderers.size());
    for (const std::shared_ptr<Renderer>& renderer : renderData.Renderers)
    {
        if (!renderer)
            continue;

        const std::shared_ptr<GameObject> gameObject = renderer->GetGameObject();
        const std::shared_ptr<DrawableGeometry> geometry = renderer->GetGeometry();
        if (!gameObject || !geometry)
            continue;

        if (!frustum.IsVisible(renderer->GetAABB()))
            continue;

        const std::shared_ptr<Material> material = renderer->GetMaterial();

        DrawItem item;
        item.Geometry = geometry;
        item.RasterizerDescriptor = material ? material->RasterizerDescriptor : GraphicsBackendRasterizerDescriptor{};
        item.ModelMatrix = renderer->GetModelMatrix();
        item.ObjectId = static_cast<uint32_t>(gameObject->GetUniqueID()) + 1;
        m_DrawItems.push_back(std::move(item));
    }
}

void ObjectPickPass::Execute(const RenderData& renderData)
{
    Profiler::Marker marker("ObjectPickPass::Execute");

    const PickRequest pickRequest = m_PickRequest;
    m_PickRequest = PickRequest::NONE;

    // Without handles there is nothing to grab. Without objects the click is still on empty space and clears the selection
    if (pickRequest == PickRequest::NONE || (pickRequest == PickRequest::AXES && m_DrawItems.empty()))
        return;

    const uint32_t width = static_cast<uint32_t>(renderData.Viewport.x);
    const uint32_t height = static_cast<uint32_t>(renderData.Viewport.y);
    if (width == 0 || height == 0 || m_PickPosition.x < 0 || m_PickPosition.y < 0 || m_PickPosition.x >= width || m_PickPosition.y >= height)
        return;

    if (!m_Shader || !m_Shader->IsValid() || !m_CopyShader || !m_CopyShader->IsValid())
        return;

    CheckTargets(width, height);
    DrawItems(renderData);

    uint32_t objectId;
    if (!ReadObjectId(width, height, objectId))
        return;

    if (pickRequest == PickRequest::AXES)
        m_DragAxis = static_cast<int>(objectId) - 1;
    else
        Select(objectId, m_PickAdditive);
}

void ObjectPickPass::CheckTargets(uint32_t width, uint32_t height)
{
    if (!m_IdTarget.Texture || m_IdTarget.Texture->GetWidth() != width || m_IdTarget.Texture->GetHeight() != height)
        m_IdTarget = ObjectPickPassLocal::CreateTarget(width, height, ObjectPickPassLocal::k_IdFormat, "ObjectPick/IdRT");

    if (!m_DepthTarget.Texture || m_DepthTarget.Texture->GetWidth() != width || m_DepthTarget.Texture->GetHeight() != height)
    {
        const TextureInternalFormat depthFormat = GraphicsBackend::Current()->GetName() == GraphicsBackendName::METAL ? TextureInternalFormat::DEPTH_32_STENCIL_8 : TextureInternalFormat::DEPTH_24_STENCIL_8;
        m_DepthTarget = ObjectPickPassLocal::CreateTarget(width, height, depthFormat, "ObjectPick/DepthRT");
    }
}

void ObjectPickPass::DrawItems(const RenderData& renderData)
{
    const GraphicsBackendRenderTargetDescriptor colorTarget{ .Attachment = FramebufferAttachment::COLOR_ATTACHMENT0, .Texture = m_IdTarget.Texture->GetBackendTexture(), .LoadAction = LoadAction::CLEAR, .StoreAction = StoreAction::STORE };
    const GraphicsBackendRenderTargetDescriptor depthTarget{ .Attachment = FramebufferAttachment::DEPTH_STENCIL_ATTACHMENT, .Texture = m_DepthTarget.Texture->GetBackendTexture(), .LoadAction = LoadAction::CLEAR, .StoreAction = StoreAction::DONT_CARE };
    GraphicsBackend::Current()->AttachRenderTarget(colorTarget);
    GraphicsBackend::Current()->AttachRenderTarget(depthTarget);

    GraphicsBackend::Current()->SetClearColor(ObjectPickPassLocal::k_NoObjectId, 0, 0, 0);
    GraphicsBackend::Current()->SetClearDepth(1);

    Graphics::SetCameraData(renderData.ViewMatrix, renderData.ProjectionMatrix, renderData.NearPlane, renderData.FarPlane);

    GraphicsBackend::Current()->BeginRenderPass("Object Pick Pass");
    {
        Profiler::GPUMarker gpuMarker("Object Pick Pass");

        GraphicsBackend::Current()->SetViewport(0, 0, renderData.Viewport.x, renderData.Viewport.y, 0, 1);
        GraphicsBackend::Current()->SetScissorRect(0, 0, renderData.Viewport.x, renderData.Viewport.y);

        GraphicsBackend::Current()->SetBlendState(GraphicsBackendBlendDescriptor{});
        GraphicsBackend::Current()->SetStencilState(GraphicsBackendStencilDescriptor{});

        // One draw per object: each needs its own id, so draws are never instanced
        for (const DrawItem& item : m_DrawItems)
        {
            const DrawableGeometry& geometry = *item.Geometry;

            ObjectPickPassLocal::ObjectIdData data{};
            data.ModelMatrix = item.ModelMatrix;
            data.ObjectId = item.ObjectId;

            const uint64_t offset = m_ConstantsBuffer->SetData(&data, 0, sizeof(data));
            GraphicsBackend::Current()->BindConstantBuffer(m_ConstantsBuffer->GetBackendBuffer(), 0, offset, sizeof(data));

            GraphicsBackend::Current()->SetDepthState(item.DepthDescriptor);
            GraphicsBackend::Current()->SetRasterizerState(item.RasterizerDescriptor);
            GraphicsBackend::Current()->UseProgram(m_Shader->GetProgram(geometry.GetVertexAttributes(), geometry.GetPrimitiveType()));

            if (geometry.HasIndexes())
                GraphicsBackend::Current()->DrawElements(geometry.GetGraphicsBackendGeometry(), geometry.GetPrimitiveType(), geometry.GetElementsCount(), geometry.GetIndicesDataType());
            else
                GraphicsBackend::Current()->DrawArrays(geometry.GetGraphicsBackendGeometry(), geometry.GetPrimitiveType(), 0, geometry.GetElementsCount());
        }
    }
    GraphicsBackend::Current()->EndRenderPass();

    // Other passes expect the default clear color
    GraphicsBackend::Current()->SetClearColor(0, 0, 0, 0);

    m_DrawItems.clear();
}

bool ObjectPickPass::ReadObjectId(uint32_t width, uint32_t height, uint32_t& outObjectId)
{
    Profiler::Marker marker("ObjectPickPass::ReadObjectId");

    // The shader flips the row on backends that store textures bottom-up
    ObjectPickPassLocal::ObjectPickCopyData data{};
    data.PickPosition[0] = static_cast<uint32_t>(m_PickPosition.x);
    data.PickPosition[1] = static_cast<uint32_t>(m_PickPosition.y);
    data.TextureSize[0] = width;
    data.TextureSize[1] = height;

    GraphicsBackend::Current()->BeginComputePass("Object Pick Copy Id");
    {
        Profiler::GPUMarker gpuMarker("Object Pick Copy Id");

        const uint64_t offset = m_ConstantsBuffer->SetData(&data, 0, sizeof(data));
        GraphicsBackend::Current()->BindConstantBuffer(m_ConstantsBuffer->GetBackendBuffer(), 0, offset, sizeof(data));

        GraphicsBackend::Current()->BindTexture(m_IdTarget.View->GetBackendTextureView(), 0);
        GraphicsBackend::Current()->BindRWBuffer(m_PickedIdBufferView->GetBackendBufferView(), 0);

        GraphicsBackend::Current()->UseProgram(m_CopyShader->GetProgram());
        GraphicsBackend::Current()->Dispatch(1, 1, 1);
    }
    GraphicsBackend::Current()->EndComputePass();

    GraphicsBackend::Current()->SignalFence(m_CopyFence);
    GraphicsBackend::Current()->WaitForFence(m_CopyFence);

    GraphicsBackend::Current()->BeginCopyPass("Object Pick Readback Copy");
    {
        Profiler::GPUMarker gpuMarker("Object Pick Readback Copy", GPUQueue::COPY);
        GraphicsBackend::Current()->CopyBufferSubData(m_PickedIdBuffer->GetBackendBuffer(), m_ReadbackBuffer->GetBackendBuffer(), 0, 0, sizeof(uint32_t));
    }
    GraphicsBackend::Current()->EndCopyPass();

    return GraphicsBackend::Current()->ReadbackBuffer(m_ReadbackBuffer->GetBackendBuffer(), 0, sizeof(outObjectId), &outObjectId);
}

void ObjectPickPass::Select(uint32_t objectId, bool additive)
{
    std::shared_ptr<GameObject> pickedGameObject = nullptr;
    if (objectId != ObjectPickPassLocal::k_NoObjectId && Scene::Current)
    {
        const int uniqueId = static_cast<int>(objectId - 1);
        pickedGameObject = Scene::Current->FindGameObject([uniqueId](const GameObject* go) { return go->GetUniqueID() == uniqueId; });
    }

    Hierarchy::SelectGameObject(pickedGameObject, additive);
}

#endif
