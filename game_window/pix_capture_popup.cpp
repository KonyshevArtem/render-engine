#ifdef ENABLE_IMGUI

#include "pix_capture_popup.h"
#include "graphics_backend_api.h"
#include "imgui.h"

#include <filesystem>

namespace PixCapturePopupLocal
{
    constexpr float k_Padding = 10.0f;

    std::filesystem::path s_CapturePath;
    bool s_IsVisible = false;
}

void PixCapturePopup::Draw()
{
    using namespace PixCapturePopupLocal;

    std::filesystem::path finishedCapturePath;
    if (GraphicsBackend::Current()->PollFinishedPixCapture(finishedCapturePath))
    {
        s_CapturePath = finishedCapturePath;
        s_IsVisible = true;
    }

    if (!s_IsVisible)
        return;

    // Top-right corner of the area below the main menu bar
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - k_Padding, viewport->WorkPos.y + k_Padding), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowViewport(viewport->ID);

    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking;

    if (ImGui::Begin("##PixCapturePopup", nullptr, flags))
    {
        ImGui::TextUnformatted("PIX capture saved");
        ImGui::TextUnformatted(s_CapturePath.filename().string().c_str());

        if (ImGui::Button("Open"))
        {
            GraphicsBackend::Current()->OpenPixCapture(s_CapturePath);
            s_IsVisible = false;
        }

        ImGui::SameLine();
        if (ImGui::Button("Close"))
            s_IsVisible = false;

        // A click anywhere on the popup outside the buttons dismisses it too
        if (ImGui::IsWindowHovered() && !ImGui::IsAnyItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            s_IsVisible = false;
    }
    ImGui::End();
}

#endif
