#ifndef RENDER_ENGINE_INSPECTOR_WINDOW_H
#define RENDER_ENGINE_INSPECTOR_WINDOW_H

#ifdef ENABLE_IMGUI

#include "base_window.h"
#include "quaternion/quaternion.h"
#include "vector3/vector3.h"

#include <memory>

class GameObject;

// Shows the name and the local transform of the selected gameObject
class InspectorWindow : public BaseWindow
{
public:
    InspectorWindow();
    ~InspectorWindow() override = default;

protected:
    void DrawInternal() override;

private:
    // Euler angles are kept between frames while the rotation is edited here, so that dragging a value
    // is not snapped to another set of angles for the same rotation (e.g. X past 90 degrees)
    std::weak_ptr<GameObject> m_EulerTarget;
    Quaternion m_EulerSourceRotation;
    Vector3 m_EulerAngles;

    void DrawTransform(const std::shared_ptr<GameObject> &go);
    static void DrawComponents(const std::shared_ptr<GameObject> &go);
};

#endif

#endif //RENDER_ENGINE_INSPECTOR_WINDOW_H
