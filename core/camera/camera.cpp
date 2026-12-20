#include "camera.h"
#include "graphics/graphics.h"
#include "gameObject/gameObject.h"
#include "editor/inspector_fields.h"

#include <algorithm>

#include <memory>

std::shared_ptr<Camera> Camera::Create(const nlohmann::json& componentData)
{
    float fov = 80;
    float nearClipPlane = 0.01;
    float farClipPlane = 100;

    if (componentData.contains("Fov"))
        componentData.at("Fov").get_to(fov);
    if (componentData.contains("NearClip"))
        componentData.at("NearClip").get_to(nearClipPlane);
    if (componentData.contains("FarClip"))
        componentData.at("FarClip").get_to(farClipPlane);

    std::shared_ptr<Camera> camera = std::make_shared<Camera>(fov, nearClipPlane, farClipPlane);
    Camera::Current = camera;
    return camera;
}

DEFINE_COMPONENT_DEFAULT_ASYNC_CONSTRUCTOR(Camera)

std::shared_ptr<Camera> Camera::Current = nullptr;

Camera::Camera(float fov, float nearClipPlane, float farClipPlane) :
    m_Fov(fov),
    m_NearClipPlane(nearClipPlane),
    m_FarClipPlane(farClipPlane),
    m_ProjectionMatrix(Matrix4x4::Identity()),
    m_ScreenWidth(0),
    m_ScreenHeight(0)
{
}

void Camera::SetFov(float fov)
{
    m_Fov = std::clamp(fov, 1.0f, 179.0f);
}

void Camera::SetNearClipPlane(float nearClipPlane)
{
    m_NearClipPlane = std::max(nearClipPlane, 0.0001f);
}

void Camera::SetFarClipPlane(float farClipPlane)
{
    m_FarClipPlane = farClipPlane;
}

#if RENDER_ENGINE_EDITOR
void Camera::DrawInspector(InspectorFields& fields)
{
    float fov = m_Fov;
    if (fields.DrawFloat("Fov", fov, 0.1f, 1.0f, 179.0f))
        SetFov(fov);

    // Keep the near plane in front of the far plane
    float nearClipPlane = m_NearClipPlane;
    if (fields.DrawFloat("Near Clip", nearClipPlane, 0.001f, 0.0001f, m_FarClipPlane - 0.001f))
        SetNearClipPlane(nearClipPlane);

    float farClipPlane = m_FarClipPlane;
    if (fields.DrawFloat("Far Clip", farClipPlane, 0.1f, m_NearClipPlane + 0.001f, 1000000.0f))
        SetFarClipPlane(farClipPlane);
}
#endif
