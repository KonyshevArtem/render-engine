#ifndef RENDER_ENGINE_ENGINE_VIEW_H
#define RENDER_ENGINE_ENGINE_VIEW_H

#include "vector2/vector2.h"

// Editor UI around the game: menu bar, dockspace and editor windows, including the game windows
class EngineView
{
public:
    EngineView();
    ~EngineView();

    void Render();

    bool ShouldCloseWindow() const;
    bool CaptureKeyboard() const;
    bool CaptureMouse() const;

    // Overrides the window size with the size of the main game window, if the game is shown in one
    void GetRenderSize(int& width, int& height) const;
    // Converts OS window coordinates to pixel coordinates of the rendered game image
    Vector2 ToGamePosition(float x, float y) const;

private:
    bool m_CloseFlag = false;
};

#endif
