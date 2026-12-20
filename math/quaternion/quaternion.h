#ifndef RENDER_ENGINE_QUATERNION_H
#define RENDER_ENGINE_QUATERNION_H

#include "vector3/vector3.h"

struct [[nodiscard]] Quaternion
{
public:
    float x;
    float y;
    float z;
    float w;

    Quaternion();

    Quaternion(float _x, float _y, float _z, float _w);

    static Quaternion AngleAxis(float _angleDeg, const Vector3 &_axis);

    // Rotation from euler angles in degrees, applied around Z first, then X, then Y
    static Quaternion Euler(const Vector3 &_anglesDeg);

    // Euler angles in degrees that Euler turns back into this rotation. X is in [-90, 90], Y and Z in [-180, 180]
    Vector3 ToEuler() const;

    Quaternion Inverse() const;

    Quaternion operator*(const Quaternion &_quaternion) const;

    Vector3 operator*(const Vector3 &_vector) const;
};

#endif //RENDER_ENGINE_QUATERNION_H
