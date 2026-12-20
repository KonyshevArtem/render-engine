#ifndef RENDER_ENGINE_LIGHT_H
#define RENDER_ENGINE_LIGHT_H

#include "component/component.h"
#include "quaternion/quaternion.h"
#include "vector3/vector3.h"

enum class LightType
{
    DIRECTIONAL,
    POINT,
    SPOT
};

class Light : public Component
{
public:
    DECLARE_COMPONENT_CONSTRUCTORS(Light)

    Light();
    virtual ~Light();

    Light(const Light &) = delete;
    Light(Light &&)      = delete;

    Light &operator=(const Light &) = delete;
    Light &operator=(Light &&) = delete;

#if RENDER_ENGINE_EDITOR
    void DrawInspector(InspectorFields& fields) override;
#endif

	LightType Type = LightType::DIRECTIONAL;
	Vector3 Intensity;
	// Point and spot lights only
	float Range = 10;
	// Spot lights only. Half of the cone angle, in degrees
	float CutOffAngle = 30;
    std::vector<uint32_t> PunctualShadowAtlasSlots;

private:
    static std::vector<Light*> s_Lights;
    int m_Index;

    friend class RenderData;
};

#endif //RENDER_ENGINE_LIGHT_H
