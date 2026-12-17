#include "engine_view.h"
#include "graphics_backend_api.h"

#ifdef ENABLE_IMGUI
#include "top_menu_bar.h"
#include "window_manager.h"
#include "pix_capture_popup.h"
#include "windows/game_window.h"
#include "graphics/graphics.h"
#include "imgui.h"
#endif

EngineView::EngineView()
{
#ifdef ENABLE_IMGUI
    // The game is shown inside game windows instead of being blitted to the backbuffer
    Graphics::SetRenderToTexture(true);
    WindowManager::Create<GameWindow>();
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

    const ImGuiID dockspaceId = ImGui::DockSpaceOverViewport(0, ImGui::GetMainViewport());
    GameWindow::SetDefaultDockId(dockspaceId);

    WindowManager::DrawAllWindows();
    PixCapturePopup::Draw();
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
