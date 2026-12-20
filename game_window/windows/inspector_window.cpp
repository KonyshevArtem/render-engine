#ifdef ENABLE_IMGUI

#include "inspector_window.h"
#include "gameObject/gameObject.h"
#include "editor/hierarchy.h"
#include "editor/inspector_fields.h"
#include "component/component.h"
#include "imgui.h"
#include "imgui_stdlib.h"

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

    ImGuiSliderFlags GetClampFlags(float min, float max)
    {
        return min < max ? ImGuiSliderFlags_AlwaysClamp : ImGuiSliderFlags_None;
    }

    class ImGuiInspectorFields : public InspectorFields
    {
    public:
        bool DrawFloat(const char *label, float &value, float speed, float min, float max) override
        {
            return ImGui::DragFloat(label, &value, speed, min, max, "%.3f", GetClampFlags(min, max));
        }

        bool DrawInt(const char *label, int &value, int min, int max) override
        {
            return ImGui::DragInt(label, &value, 1.0f, min, max, "%d", GetClampFlags(static_cast<float>(min), static_cast<float>(max)));
        }

        bool DrawBool(const char *label, bool &value) override
        {
            return ImGui::Checkbox(label, &value);
        }

        bool DrawVector3(const char *label, Vector3 &value, float speed, float min, float max) override
        {
            return ImGui::DragFloat3(label, reinterpret_cast<float *>(&value), speed, min, max, "%.3f", GetClampFlags(min, max));
        }

        bool DrawEnum(const char *label, int &value, std::span<const char *const> options) override
        {
            return ImGui::Combo(label, &value, options.data(), static_cast<int>(options.size()));
        }

        void DrawReadOnlyText(const char *label, const std::string &value) override
        {
            // A read-only input, so that a long path can be scrolled and copied
            std::string text = value.empty() ? "None" : value;
            ImGui::InputText(label, &text, ImGuiInputTextFlags_ReadOnly);
        }
    };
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

void InspectorWindow::DrawComponents(const std::shared_ptr<GameObject> &go)
{
    InspectorWindowLocal::ImGuiInspectorFields fields;

    const std::vector<std::shared_ptr<Component>> &components = go->GetComponents();
    for (int i = 0; i < components.size(); ++i)
    {
        const std::shared_ptr<Component> &component = components[i];

        ImGui::PushID(i);
        if (ImGui::CollapsingHeader(component->GetTypeName(), ImGuiTreeNodeFlags_DefaultOpen))
            component->DrawInspector(fields);
        ImGui::PopID();
    }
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
    ImGui::Checkbox("##Active", &go->Active);
    ImGui::SameLine();
    ImGui::TextUnformatted(go->Name.c_str());
    DrawTransform(go);
    DrawComponents(go);
    ImGui::PopID();
}

#endif
