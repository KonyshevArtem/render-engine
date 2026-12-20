#include "quaternion.h"
#include "vector3/vector3.h"
#include <cmath>

Quaternion::Quaternion() :
    Quaternion(0, 0, 0, 1)
{
}

Quaternion::Quaternion(float _x, float _y, float _z, float _w) :
    x(_x), y(_y), z(_z), w(_w)
{
}

Quaternion Quaternion::AngleAxis(float _angleDeg, const Vector3 &_axis)
{
    auto normAxis     = _axis.Normalize();
    auto angleRadians = _angleDeg * static_cast<float>(M_PI) / 180;
    auto sin          = sinf(angleRadians / 2);
    return {
            normAxis.x * sin,
            normAxis.y * sin,
            normAxis.z * sin,
            cosf(angleRadians / 2)};
}

Quaternion Quaternion::Euler(const Vector3 &_anglesDeg)
{
    return AngleAxis(_anglesDeg.y, Vector3(0, 1, 0)) *
           AngleAxis(_anglesDeg.x, Vector3(1, 0, 0)) *
           AngleAxis(_anglesDeg.z, Vector3(0, 0, 1));
}

Vector3 Quaternion::ToEuler() const
{
    // Elements of the rotation matrix Ry * Rx * Rz
    const float m02 = 2 * (x * z + w * y);
    const float m12 = 2 * (y * z - w * x);
    const float m22 = 1 - 2 * (x * x + y * y);
    const float m10 = 2 * (x * y + w * z);
    const float m11 = 1 - 2 * (x * x + z * z);
    const float m00 = 1 - 2 * (y * y + z * z);
    const float m20 = 2 * (x * z - w * y);

    constexpr float radToDeg = 180.0f / static_cast<float>(M_PI);

    // m10 and m11 are cos(X) * sin(Z) and cos(X) * cos(Z)
    const float cosX = sqrtf(m10 * m10 + m11 * m11);
    const float angleX = atan2f(-m12, cosX) * radToDeg;

    // Gimbal lock: Y and Z rotate around the same axis, so put all of it into Y
    if (cosX < 1e-5f)
        return {angleX, atan2f(-m20, m00) * radToDeg, 0};

    return {angleX, atan2f(m02, m22) * radToDeg, atan2f(m10, m11) * radToDeg};
}

Quaternion Quaternion::Inverse() const
{
    return {-x, -y, -z, w};
}

Quaternion Quaternion::operator*(const Quaternion &_quaternion) const
{
    return {
            x * _quaternion.w + y * _quaternion.z - z * _quaternion.y + w * _quaternion.x,
            -x * _quaternion.z + y * _quaternion.w + z * _quaternion.x + w * _quaternion.y,
            x * _quaternion.y - y * _quaternion.x + z * _quaternion.w + w * _quaternion.z,
            -x * _quaternion.x - y * _quaternion.y - z * _quaternion.z + w * _quaternion.w};
}

Vector3 Quaternion::operator*(const Vector3 &_vector) const
{
    auto u = Vector3(x, y, z);
    auto t = Vector3::Cross(u, _vector) * 2;
    return _vector + t * w + Vector3::Cross(u, t);
}
