#if RENDER_ENGINE_EDITOR

#ifndef RENDER_ENGINE_INSPECTOR_FIELDS_H
#define RENDER_ENGINE_INSPECTOR_FIELDS_H

#include "vector3/vector3.h"

#include <span>
#include <string>

// Draws editable fields of a component in the editor inspector, without components depending on the UI library.
// Every Draw call that edits a value returns true on the frames where the user changed it
class InspectorFields
{
public:
    virtual ~InspectorFields() = default;

    // No limits when min and max are equal
    virtual bool DrawFloat(const char* label, float& value, float speed = 0.1f, float min = 0, float max = 0) = 0;
    virtual bool DrawInt(const char* label, int& value, int min, int max) = 0;
    virtual bool DrawBool(const char* label, bool& value) = 0;
    // No limits when min and max are equal
    virtual bool DrawVector3(const char* label, Vector3& value, float speed = 0.1f, float min = 0, float max = 0) = 0;
    // value is an index into options
    virtual bool DrawEnum(const char* label, int& value, std::span<const char* const> options) = 0;
    // Read-only text, e.g. the path of an asset
    virtual void DrawReadOnlyText(const char* label, const std::string& value) = 0;
};

#endif

#endif //RENDER_ENGINE_INSPECTOR_FIELDS_H
