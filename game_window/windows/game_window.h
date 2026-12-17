#ifndef RENDER_ENGINE_GAME_WINDOW_H
#define RENDER_ENGINE_GAME_WINDOW_H

#ifdef ENABLE_IMGUI

#include "base_window.h"
#include "vector2/vector2.h"

#include <vector>

// Shows the final game image. Several can be open at once; the game renders at the size of the main one
class GameWindow : public BaseWindow
{
public:
    GameWindow();
    ~GameWindow() override;

    // Fills the whole OS window, over the menu bar and the other editor windows. Only one game window can be fullscreen at a time
    void SetFullscreen(bool fullscreen);
    bool IsFullscreen() const { return m_Fullscreen; }

    bool IsHovered() const { return m_Hovered; }
    bool IsFocused() const { return m_Focused; }
    // Image placement inside the OS window, in pixels. Zero size until the window is first drawn
    const Vector2& GetImagePosition() const { return m_ImagePosition; }
    const Vector2& GetImageSize() const { return m_ImageSize; }

    // Converts OS window coordinates to pixel coordinates of an image rendered at renderSize
    Vector2 ToRenderPosition(float x, float y, const Vector2& renderSize) const;

    static const std::vector<GameWindow*>& GetInstances();
    // The game window the user focused last, or the oldest one if none was focused yet. Null when all are closed
    static GameWindow* GetMain();
    static GameWindow* GetHovered();
    static bool IsAnyFocused();

    // New game windows dock into this node the first time they appear
    static void SetDefaultDockId(unsigned int dockId);

protected:
    void DrawTopBar() override;
    void DrawInternal() override;
    int GetWindowFlags() const override;
    void OnBeforeBegin() override;
    void OnAfterBegin() override;

private:
    Vector2 m_ImagePosition;
    Vector2 m_ImageSize;
    bool m_Hovered = false;
    bool m_Focused = false;

    bool m_Fullscreen = false;
    bool m_FullscreenChanged = false;
    int m_PushedStyleVars = 0;

    // Where the window was before going fullscreen: a dock node, or a floating rect when the dock id is 0
    unsigned int m_RestoreDockId = 0;
    Vector2 m_RestorePosition;
    Vector2 m_RestoreSize;
};

#endif // ENABLE_IMGUI

#endif // RENDER_ENGINE_GAME_WINDOW_H
