#ifdef ENABLE_IMGUI

#include "inspector_window.h"
#include "gameObject/gameObject.h"
#include "editor/hierarchy.h"
#include "imgui.h"

#include <typeinfo>

namespace InspectorWindowLocal
{
    bool IsSameRotation(const Quaternion &a, const Quaternion &b)
    {
        return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w;
    }

    bool DrawVector3(const char *label, Vector3 &value, float speed)
    {
        return ImGui::DragFloat3(label, reinterpret_cast<float *>(&value), speed, 0.0f, 0.0f, "%.3f");
    }
}

InspectorWindow::InspectorWindow() :
        BaseWindow(400, 300, "Inspector", typeid(InspectorWindow).hash_code(), false)
{
}

void InspectorWindow::DrawTransform(const std::shared_ptr<GameObject> &go)
{
    ImGui::SeparatorText("Transform");

    Vector3 position = go->GetLocalPosition();
    if (InspectorWindowLocal::DrawVector3("Position", position, 0.05f))
        go->SetLocalPosition(position);

    // Recompute the angles only when another object is shown or the rotation was changed outside this window
    const Quaternion &rotation = go->GetLocalRotation();
    if (m_EulerTarget.lock() != go || !InspectorWindowLocal::IsSameRotation(rotation, m_EulerSourceRotation))
    {
        m_EulerTarget = go;
        m_EulerSourceRotation = rotation;
        m_EulerAngles = rotation.ToEuler();
    }

    if (InspectorWindowLocal::DrawVector3("Rotation", m_EulerAngles, 0.5f))
    {
        go->SetLocalRotation(Quaternion::Euler(m_EulerAngles));
        m_EulerSourceRotation = go->GetLocalRotation();
    }

    Vector3 scale = go->GetLocalScale();
    if (InspectorWindowLocal::DrawVector3("Scale", scale, 0.01f))
        go->SetLocalScale(scale);
}

void InspectorWindow::DrawInternal()
{
    const auto &selectedGameObjects = Hierarchy::GetSelectedGameObjects();

    if (selectedGameObjects.empty())
    {
        ImGui::TextDisabled("No object selected");
        return;
    }

    if (selectedGameObjects.size() > 1)
    {
        ImGui::TextDisabled("%zu objects selected", selectedGameObjects.size());
        return;
    }

    const std::shared_ptr<GameObject> &go = *selectedGameObjects.begin();

    ImGui::PushID(go->GetUniqueID());
    ImGui::TextUnformatted(go->Name.c_str());
    DrawTransform(go);
    ImGui::PopID();
}

#endif
