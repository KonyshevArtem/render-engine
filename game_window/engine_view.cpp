#include "engine_view.h"
#include "graphics_backend_api.h"

#ifdef ENABLE_IMGUI
#include "top_menu_bar.h"
#include "window_manager.h"
#include "pix_capture_popup.h"
#include "windows/game_window.h"
#include "windows/scene_hierarchy_window.h"
#include "windows/inspector_window.h"
#include "graphics/graphics.h"
#include "imgui.h"
#include "imgui_internal.h"
#endif

EngineView::EngineView()
{
#ifdef ENABLE_IMGUI
    // The game is shown inside game windows instead of being blitted to the backbuffer
    Graphics::SetRenderToTexture(true);
    m_GameWindowTitle = WindowManager::Create<GameWindow>()->GetTitle();
    m_HierarchyWindowTitle = WindowManager::Create<SceneHierarchyWindow>()->GetTitle();
    m_InspectorWindowTitle = WindowManager::Create<InspectorWindow>()->GetTitle();
#endif
}

EngineView::~EngineView()
{
#ifdef ENABLE_IMGUI
    WindowManager::CloseAllWindows();
#endif
}

void EngineView::Render()
{
#ifdef ENABLE_IMGUI
    TopMenuBar::Draw();

    // A fixed id, so that the layout saved in imgui.ini is found again on the next start
    const ImGuiID dockspaceId = ImHashStr("EditorDockSpace");

    // imgui.ini is loaded by the first NewFrame, so this is the earliest point where a saved layout can be seen
    if (!m_DefaultLayoutChecked)
    {
        m_DefaultLayoutChecked = true;
        if (!ImGui::DockBuilderGetNode(dockspaceId))
            BuildDefaultLayout(dockspaceId);
    }

    ImGui::DockSpaceOverViewport(dockspaceId, ImGui::GetMainViewport());

    const ImGuiDockNode* centralNode = ImGui::DockBuilderGetCentralNode(dockspaceId);
    GameWindow::SetDefaultDockId(centralNode ? centralNode->ID : dockspaceId);

    WindowManager::DrawAllWindows();
    PixCapturePopup::Draw();
#endif
}

void EngineView::BuildDefaultLayout(unsigned int dockspaceId) const
{
#ifdef ENABLE_IMGUI
    // Hierarchy on the left, inspector on the right, game in the middle
    ImGui::DockBuilderAddNode(dockspaceId, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspaceId, ImGui::GetMainViewport()->WorkSize);

    ImGuiID centerId = dockspaceId;
    const ImGuiID leftId = ImGui::DockBuilderSplitNode(centerId, ImGuiDir_Left, 0.2f, nullptr, &centerId);
    const ImGuiID rightId = ImGui::DockBuilderSplitNode(centerId, ImGuiDir_Right, 0.25f, nullptr, &centerId);

    ImGui::DockBuilderDockWindow(m_GameWindowTitle.c_str(), centerId);
    ImGui::DockBuilderDockWindow(m_HierarchyWindowTitle.c_str(), leftId);
    ImGui::DockBuilderDockWindow(m_InspectorWindowTitle.c_str(), rightId);
    ImGui::DockBuilderFinish(dockspaceId);
#endif
}

bool EngineView::ShouldCloseWindow() const
{
    return m_CloseFlag;
}

bool EngineView::CaptureKeyboard() const
{
#ifdef ENABLE_IMGUI
    return ImGui::GetIO().WantCaptureKeyboard && !GameWindow::IsAnyFocused();
#else
    return false;
#endif
}

bool EngineView::CaptureMouse() const
{
#ifdef ENABLE_IMGUI
    return ImGui::GetIO().WantCaptureMouse && !GameWindow::GetHovered();
#else
    return false;
#endif
}

void EngineView::GetRenderSize(int& width, int& height) const
{
#ifdef ENABLE_IMGUI
    const GameWindow* mainWindow = GameWindow::GetMain();
    if (!mainWindow)
        return;

    const Vector2& size = mainWindow->GetImageSize();
    if (size.x >= 1 && size.y >= 1)
    {
        width = static_cast<int>(size.x);
        height = static_cast<int>(size.y);
    }
#endif
}

Vector2 EngineView::ToGamePosition(float x, float y) const
{
#ifdef ENABLE_IMGUI
    const GameWindow* mainWindow = GameWindow::GetMain();
    if (!mainWindow)
        return Vector2(x, y);

    // Track the mouse over whichever game window it's in, mapped onto the image rendered at the main window's size
    const GameWindow* hoveredWindow = GameWindow::GetHovered();
    const GameWindow* window = hoveredWindow ? hoveredWindow : mainWindow;
    return window->ToRenderPosition(x, y, mainWindow->GetImageSize());
#else
    return Vector2(x, y);
#endif
}
