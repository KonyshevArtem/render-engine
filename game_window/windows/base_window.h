#ifndef RENDER_ENGINE_BASE_WINDOW_H
#define RENDER_ENGINE_BASE_WINDOW_H

#ifdef ENABLE_IMGUI

#include <string>

class BaseWindow
{
public:
    void Draw();

    inline bool IsOpened() const
    {
        return m_IsOpened;
    }

    // Unique ImGui window name, including the ##id suffix
    inline const std::string &GetTitle() const
    {
        return m_Title;
    }

protected:
    BaseWindow(float width, float height, const std::string &title, size_t typeHashCode, bool topBar = true);
    virtual ~BaseWindow();

    virtual void DrawTopBar(){};
    virtual void DrawInternal() = 0;

    // Extra ImGuiWindowFlags for this window
    virtual int GetWindowFlags() const { return 0; }
    // Called around ImGui::Begin, whether or not the window is visible. Style pushed in OnBeforeBegin should be popped in OnAfterBegin
    virtual void OnBeforeBegin(){};
    virtual void OnAfterBegin(){};

    int m_Id;

private:
    size_t m_TypeHashCode;

    std::string m_Title;
    bool m_IsOpened;
    float m_InitialWidth;
    float m_InitialHeight;
    bool m_TopBar;
};

#endif

#endif //RENDER_ENGINE_BASE_WINDOW_H
