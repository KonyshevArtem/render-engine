#ifdef ENABLE_IMGUI

#include "game_window.h"
#include "graphics/graphics.h"
#include "editor/gizmos/selection_axes.h"
#include "texture/texture_view.h"
#include "graphics_backend_api.h"
#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace GameWindowLocal
{
    std::vector<GameWindow*> s_Instances;
    GameWindow* s_LastFocused = nullptr;
    GameWindow* s_FullscreenWindow = nullptr;
    ImGuiID s_DefaultDockId = 0;

    // One button of a group where the button of the current mode stays pressed
    void DrawSelectionModeButton(const char* label, SelectionAxes::Mode mode)
    {
        const bool isCurrent = SelectionAxes::GetMode() == mode;
        if (isCurrent)
        {
            const ImVec4 color = ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive);
            ImGui::PushStyleColor(ImGuiCol_Button, color);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, color);
        }

        if (ImGui::Button(label))
            SelectionAxes::SetMode(mode);

        if (isCurrent)
            ImGui::PopStyleColor(2);
    }
}

GameWindow::GameWindow() :
    BaseWindow(1280, 720, "Game View", typeid(GameWindow).hash_code(), true)
{
    GameWindowLocal::s_Instances.push_back(this);
}

GameWindow::~GameWindow()
{
    std::erase(GameWindowLocal::s_Instances, this);
    if (GameWindowLocal::s_LastFocused == this)
        GameWindowLocal::s_LastFocused = nullptr;
    if (GameWindowLocal::s_FullscreenWindow == this)
        GameWindowLocal::s_FullscreenWindow = nullptr;
}

void GameWindow::SetFullscreen(bool fullscreen)
{
    if (fullscreen == m_Fullscreen)
        return;

    if (fullscreen)
    {
        if (GameWindowLocal::s_FullscreenWindow)
            GameWindowLocal::s_FullscreenWindow->SetFullscreen(false);
        GameWindowLocal::s_FullscreenWindow = this;

        // Called from inside this window's Begin/End, so the current window is this one
        m_RestoreDockId = ImGui::GetWindowDockID();
        m_RestorePosition = Vector2(ImGui::GetWindowPos().x, ImGui::GetWindowPos().y);
        m_RestoreSize = Vector2(ImGui::GetWindowSize().x, ImGui::GetWindowSize().y);
    }
    else if (GameWindowLocal::s_FullscreenWindow == this)
    {
        GameWindowLocal::s_FullscreenWindow = nullptr;
    }

    m_Fullscreen = fullscreen;
    m_FullscreenChanged = true;
}

const std::vector<GameWindow*>& GameWindow::GetInstances()
{
    return GameWindowLocal::s_Instances;
}

GameWindow* GameWindow::GetMain()
{
    if (GameWindowLocal::s_LastFocused)
        return GameWindowLocal::s_LastFocused;
    return GameWindowLocal::s_Instances.empty() ? nullptr : GameWindowLocal::s_Instances.front();
}

GameWindow* GameWindow::GetHovered()
{
    const auto it = std::ranges::find_if(GameWindowLocal::s_Instances, [](const GameWindow* window) { return window->IsHovered(); });
    return it != GameWindowLocal::s_Instances.end() ? *it : nullptr;
}

bool GameWindow::IsAnyFocused()
{
    return std::ranges::any_of(GameWindowLocal::s_Instances, [](const GameWindow* window) { return window->IsFocused(); });
}

void GameWindow::SetDefaultDockId(unsigned int dockId)
{
    GameWindowLocal::s_DefaultDockId = dockId;
}

Vector2 GameWindow::ToRenderPosition(float x, float y, const Vector2& renderSize) const
{
    if (m_ImageSize.x < 1 || m_ImageSize.y < 1)
        return Vector2(x, y);

    // Windows other than the main one show the same image stretched to their own size
    return Vector2(
        (x - m_ImagePosition.x) * renderSize.x / m_ImageSize.x,
        (y - m_ImagePosition.y) * renderSize.y / m_ImageSize.y);
}

int GameWindow::GetWindowFlags() const
{
    // NoNavInputs keeps ImGui from claiming the keyboard while a game window is focused
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoNavInputs;

    // Dragging inside the image is input for the game. It would also move the window if it isn't docked
    if (m_Hovered)
        flags |= ImGuiWindowFlags_NoMove;

    // NoDocking undocks the window. NoSavedSettings keeps imgui.ini at the docked layout, in case the engine is closed while fullscreen
    if (m_Fullscreen)
        flags |= ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings;

    return flags;
}

void GameWindow::OnBeforeBegin()
{
    // DrawInternal isn't called while the window is hidden, e.g. as an inactive tab
    m_Hovered = false;
    m_Focused = false;

    if (GameWindowLocal::s_DefaultDockId != 0)
        ImGui::SetNextWindowDockID(GameWindowLocal::s_DefaultDockId, ImGuiCond_FirstUseEver);

    m_PushedStyleVars = 0;
    if (m_Fullscreen)
    {
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(viewport->Pos);
        ImGui::SetNextWindowSize(viewport->Size);
        if (m_FullscreenChanged)
            ImGui::SetNextWindowFocus();

        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        m_PushedStyleVars += 2;
    }
    else if (m_FullscreenChanged)
    {
        // Go back where the window was. If its dock node is gone (e.g. it was merged away while empty), use the main dockspace
        if (m_RestoreDockId != 0)
        {
            const bool nodeExists = ImGui::DockBuilderGetNode(m_RestoreDockId) != nullptr;
            const ImGuiID dockId = nodeExists || GameWindowLocal::s_DefaultDockId == 0 ? m_RestoreDockId : GameWindowLocal::s_DefaultDockId;
            ImGui::SetNextWindowDockID(dockId, ImGuiCond_Always);
        }
        else
        {
            ImGui::SetNextWindowPos(ImVec2(m_RestorePosition.x, m_RestorePosition.y));
            ImGui::SetNextWindowSize(ImVec2(m_RestoreSize.x, m_RestoreSize.y));
        }
    }
    m_FullscreenChanged = false;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ++m_PushedStyleVars;
}

void GameWindow::OnAfterBegin()
{
    ImGui::PopStyleVar(m_PushedStyleVars);

    // Stay above the menu bar and the other windows, even when one of them gets clicked
    if (m_Fullscreen)
        ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
}

void GameWindow::DrawTopBar()
{
    GameWindowLocal::DrawSelectionModeButton("Position", SelectionAxes::Mode::POSITION);
    ImGui::SameLine(0, 1);
    GameWindowLocal::DrawSelectionModeButton("Rotation", SelectionAxes::Mode::ROTATION);
    ImGui::SameLine(0, 1);
    GameWindowLocal::DrawSelectionModeButton("Scale", SelectionAxes::Mode::SCALE);

    // Vertical inside a menu bar
    ImGui::Separator();

    if (ImGui::Button(m_Fullscreen ? "Exit Fullscreen" : "Fullscreen"))
        SetFullscreen(!m_Fullscreen);
}

void GameWindow::DrawInternal()
{
    const ImVec2 position = ImGui::GetCursorScreenPos();
    const ImVec2 size = ImGui::GetContentRegionAvail();

    // Keep the last valid size while the window is shrunk to nothing, so rendering doesn't stop
    if (size.x >= 1 && size.y >= 1)
    {
        m_ImagePosition = Vector2(position.x, position.y);
        m_ImageSize = Vector2(std::floor(size.x), std::floor(size.y));
    }

    const std::shared_ptr<TextureView> finalTextureView = Graphics::GetFinalTextureView();
    if (finalTextureView && finalTextureView->GetTexture())
    {
        // OpenGL render targets are stored bottom-up
        const GraphicsBackendName backend = GraphicsBackend::Current()->GetName();
        const bool flipY = backend == GraphicsBackendName::OPENGL || backend == GraphicsBackendName::GLES;
        const ImVec2 uv0(0, flipY ? 1.0f : 0.0f);
        const ImVec2 uv1(1, flipY ? 0.0f : 1.0f);

        ImGui::Image(GraphicsBackend::Current()->GetImGuiTextureId(finalTextureView->GetBackendTextureView()), ImVec2(m_ImageSize.x, m_ImageSize.y), uv0, uv1);
        m_Hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    }

    m_Focused = ImGui::IsWindowFocused();
    if (m_Focused)
        GameWindowLocal::s_LastFocused = this;

    const std::string stats = "Draw Calls: " + std::to_string(GraphicsBackend::Current()->GetDrawCallCount());
    const float statsHeight = ImGui::CalcTextSize(stats.c_str()).y;
    ImGui::GetWindowDrawList()->AddText(ImVec2(position.x, position.y + m_ImageSize.y - statsHeight), IM_COL32(255, 255, 255, 255), stats.c_str());
}

#endif // ENABLE_IMGUI
