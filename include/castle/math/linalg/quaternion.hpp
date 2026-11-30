// MIT License
// Copyright (c) 2026 nguyenchiemminhvu@gmail.com

/**
 * @file
 * @brief Fixed-size quaternion rotations for Castle linear algebra.
 *
 * This header provides a floating-point quaternion type for representing and
 * composing 3D rotations without heap allocation or any dependency on
 * exceptions, RTTI, virtual dispatch, or STL containers. Use it when you need
 * compact rotation storage, Hamilton-product composition, vector rotation, or
 * conversion to a 3x3 rotation matrix. Components are stored in `(w, x, y, z)`
 * order, and rotation entry points normalize the quaternion before use so
 * scaled quaternions represent the same orientation.
 *
 * @code
 * #include "castle/math/linalg/quaternion.hpp"
 *
 * const castle::math::quaternion<float> rotation =
 *     castle::math::quaternion<float>::from_axis_angle_degrees(
 *         castle::math::vector<float, 3U>(0.0F, 0.0F, 1.0F),
 *         90.0F);
 * const castle::math::vector<float, 3U> result =
 *     rotation.rotate(castle::math::vector<float, 3U>(1.0F, 0.0F, 0.0F));
 * @endcode
 */
#ifndef CASTLE_MATH_QUATERNION_HPP
#define CASTLE_MATH_QUATERNION_HPP

#include "castle/core/compiler.hpp"
#include "castle/core/error_handler.hpp"
#include "castle/core/traits.hpp"
#include "castle/core/constants.hpp"
#include "castle/math/sqrt_real.hpp"
#include "castle/math/linalg/matrix.hpp"
#include "castle/math/linalg/trigonometry.hpp"
#include "castle/math/linalg/vector.hpp"

namespace castle
{
namespace math
{

/**
 * @brief Floating-point quaternion stored as `(w, x, y, z)`.
 * @tparam T Floating-point scalar type.
 * @note Multiplication follows the Hamilton product convention.
 * @warning Rotation-related operations normalize or invert the quaternion and
 * therefore assert on the zero quaternion.
 */
template <typename T>
class quaternion
{
    static_assert(meta::is_floating_point<T>::value,
                  "math::quaternion requires a floating-point type");

public:
    using value_type = T;

    /**
     * @brief Constructs the identity rotation quaternion.
     * @return Quaternion `(1, 0, 0, 0)`.
     * @note The default value leaves vectors unchanged under `rotate()`.
     */
    CASTLE_CONSTEXPR quaternion() CASTLE_NOEXCEPT
        : w_(static_cast<T>(1)), x_(static_cast<T>(0)), y_(static_cast<T>(0)), z_(static_cast<T>(0))
    {
    }

    /**
     * @brief Constructs a quaternion from explicit `(w, x, y, z)` components.
     * @param w Scalar component.
     * @param x First vector component.
     * @param y Second vector component.
     * @param z Third vector component.
     * @return Quaternion with the supplied component values.
     * @note The constructor does not normalize the input.
     */
    CASTLE_CONSTEXPR quaternion(T w, T x, T y, T z) CASTLE_NOEXCEPT
        : w_(w), x_(x), y_(y), z_(z)
    {
    }

    /**
     * @brief Returns the scalar component.
     * @return `w`.
     * @note Components are stored in `(w, x, y, z)` order.
     */
    CASTLE_NODISCARD CASTLE_CONSTEXPR T w() CASTLE_CONST CASTLE_NOEXCEPT { return w_; }

    /**
     * @brief Returns the first vector component.
     * @return `x`.
     * @note Components are stored in `(w, x, y, z)` order.
     */
    CASTLE_NODISCARD CASTLE_CONSTEXPR T x() CASTLE_CONST CASTLE_NOEXCEPT { return x_; }

    /**
     * @brief Returns the second vector component.
     * @return `y`.
     * @note Components are stored in `(w, x, y, z)` order.
     */
    CASTLE_NODISCARD CASTLE_CONSTEXPR T y() CASTLE_CONST CASTLE_NOEXCEPT { return y_; }

    /**
     * @brief Returns the third vector component.
     * @return `z`.
     * @note Components are stored in `(w, x, y, z)` order.
     */
    CASTLE_NODISCARD CASTLE_CONSTEXPR T z() CASTLE_CONST CASTLE_NOEXCEPT { return z_; }

    /**
     * @brief Returns the squared quaternion magnitude.
     * @return `w*w + x*x + y*y + z*z`.
     * @note This avoids taking a square root.
     */
    CASTLE_NODISCARD CASTLE_CONSTEXPR T squared_length() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return static_cast<T>(w_ * w_ + x_ * x_ + y_ * y_ + z_ * z_);
    }

    /**
     * @brief Returns the quaternion magnitude.
     * @return `sqrt_real(squared_length())`.
     * @note This uses `castle::math::sqrt_real`.
     */
    CASTLE_NODISCARD T length() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return sqrt_real(squared_length());
    }

    /**
     * @brief Returns the quaternion conjugate.
     * @return Quaternion `(w, -x, -y, -z)`.
     * @note For unit quaternions this equals the inverse rotation.
     */
    CASTLE_NODISCARD quaternion conjugate() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return quaternion(w_, static_cast<T>(-x_), static_cast<T>(-y_), static_cast<T>(-z_));
    }

    /**
     * @brief Returns a unit-length copy of the quaternion.
     * @return Quaternion divided by its magnitude.
     * @warning Triggers Castle's assertion/error path for the zero quaternion.
     */
    CASTLE_NODISCARD quaternion normalized() CASTLE_CONST CASTLE_NOEXCEPT
    {
        CASTLE_CONST T len = length();
        CASTLE_ASSERT(len > static_cast<T>(0), // LCOV_EXCL_BR_LINE
                      CASTLE_ERROR_GENERIC("castle::math::quaternion::normalized: zero quaternion"));
        return quaternion(
            static_cast<T>(w_ / len),
            static_cast<T>(x_ / len),
            static_cast<T>(y_ / len),
            static_cast<T>(z_ / len));
    }

    /**
     * @brief Returns the multiplicative inverse quaternion.
     * @return `conjugate() / squared_length()`.
     * @warning Triggers Castle's assertion/error path for the zero quaternion.
     */
    CASTLE_NODISCARD quaternion inverse() CASTLE_CONST CASTLE_NOEXCEPT
    {
        CASTLE_CONST T norm = squared_length();
        CASTLE_ASSERT(norm > static_cast<T>(0), // LCOV_EXCL_BR_LINE
                      CASTLE_ERROR_GENERIC("castle::math::quaternion::inverse: zero quaternion"));
        return conjugate() / norm;
    }

    /**
     * @brief Returns the Hamilton product of two quaternions.
     * @param other Right-hand quaternion operand.
     * @return Product `(*this) * other`.
     * @note When used as active rotations through `rotate()`, the product
     * applies `other` first and then `*this`.
     */
    CASTLE_NODISCARD quaternion operator*(CASTLE_CONST quaternion& other) CASTLE_CONST CASTLE_NOEXCEPT
    {
        return quaternion(
            static_cast<T>(w_ * other.w_ - x_ * other.x_ - y_ * other.y_ - z_ * other.z_),
            static_cast<T>(w_ * other.x_ + x_ * other.w_ + y_ * other.z_ - z_ * other.y_),
            static_cast<T>(w_ * other.y_ - x_ * other.z_ + y_ * other.w_ + z_ * other.x_),
            static_cast<T>(w_ * other.z_ + x_ * other.y_ - y_ * other.x_ + z_ * other.w_));
    }

    /**
     * @brief Divides every component by `scalar`.
     * @param scalar Scalar divisor.
     * @return Quaternion whose stored components are divided by `scalar`.
     * @warning Triggers Castle's assertion/error path when `scalar == 0`.
     */
    CASTLE_NODISCARD quaternion operator/(T scalar) CASTLE_CONST CASTLE_NOEXCEPT
    {
        CASTLE_ASSERT(scalar != static_cast<T>(0), // LCOV_EXCL_BR_LINE
                      CASTLE_ERROR_GENERIC("castle::math::quaternion: division by zero"));
        return quaternion(
            static_cast<T>(w_ / scalar),
            static_cast<T>(x_ / scalar),
            static_cast<T>(y_ / scalar),
            static_cast<T>(z_ / scalar));
    }

    /**
     * @brief Rotates a 3D vector using this quaternion.
     * @param value Column vector to rotate.
     * @return Rotated vector.
     * @note The implementation evaluates `q * p * q.conjugate()` with a
     * normalized copy `q`.
     * @warning Triggers Castle's assertion/error path for the zero quaternion.
     */
    CASTLE_NODISCARD vector<T, 3U> rotate(CASTLE_CONST vector<T, 3U>& value) CASTLE_CONST CASTLE_NOEXCEPT
    {
        // Rotation uses the unit quaternion represented by the stored coefficients.
        CASTLE_CONST quaternion q = normalized();
        CASTLE_CONST quaternion p(static_cast<T>(0), value[0U], value[1U], value[2U]);
        CASTLE_CONST quaternion rotated = q * p * q.conjugate();
        return vector<T, 3U>(rotated.x_, rotated.y_, rotated.z_);
    }

    /**
     * @brief Converts the quaternion to a 3x3 rotation matrix.
     * @return Row-major matrix that rotates column vectors.
     * @note The returned matrix is compatible with `castle::math::matrix` and
     * `castle::math::transform` conventions.
     * @warning Triggers Castle's assertion/error path for the zero quaternion.
     */
    CASTLE_NODISCARD matrix<T, 3U, 3U> to_matrix() CASTLE_CONST CASTLE_NOEXCEPT
    {
        CASTLE_CONST quaternion q = normalized();
        CASTLE_CONST T xx = static_cast<T>(q.x_ * q.x_);
        CASTLE_CONST T yy = static_cast<T>(q.y_ * q.y_);
        CASTLE_CONST T zz = static_cast<T>(q.z_ * q.z_);
        CASTLE_CONST T xy = static_cast<T>(q.x_ * q.y_);
        CASTLE_CONST T xz = static_cast<T>(q.x_ * q.z_);
        CASTLE_CONST T yz = static_cast<T>(q.y_ * q.z_);
        CASTLE_CONST T wx = static_cast<T>(q.w_ * q.x_);
        CASTLE_CONST T wy = static_cast<T>(q.w_ * q.y_);
        CASTLE_CONST T wz = static_cast<T>(q.w_ * q.z_);
        CASTLE_CONST T two = static_cast<T>(2);

        return matrix<T, 3U, 3U>(
            static_cast<T>(1 - two * (yy + zz)), static_cast<T>(two * (xy - wz)),     static_cast<T>(two * (xz + wy)),
            static_cast<T>(two * (xy + wz)),     static_cast<T>(1 - two * (xx + zz)), static_cast<T>(two * (yz - wx)),
            static_cast<T>(two * (xz - wy)),     static_cast<T>(two * (yz + wx)),     static_cast<T>(1 - two * (xx + yy)));
    }

    /**
     * @brief Compares two quaternions component by component for exact equality.
     * @param other Quaternion compared with `*this`.
     * @return `true` when all stored components match exactly.
     * @warning For floating-point tolerance checks, compare components
     * explicitly with `castle::math::near_equal()`.
     */
    CASTLE_CONSTEXPR bool operator==(CASTLE_CONST quaternion& other) CASTLE_CONST CASTLE_NOEXCEPT
    {
        return w_ == other.w_ && x_ == other.x_ && y_ == other.y_ && z_ == other.z_; // LCOV_EXCL_BR_LINE
    }

    /**
     * @brief Compares two quaternions component by component for exact inequality.
     * @param other Quaternion compared with `*this`.
     * @return `true` when any stored component differs exactly.
     * @warning For floating-point tolerance checks, compare components
     * explicitly with `castle::math::near_equal()`.
     */
    CASTLE_CONSTEXPR bool operator!=(CASTLE_CONST quaternion& other) CASTLE_CONST CASTLE_NOEXCEPT
    {
        return !(*this == other);
    }

    /**
     * @brief Builds a quaternion from an axis-angle rotation in radians.
     * @param axis Rotation axis.
     * @param radians Rotation angle in radians.
     * @return Unit quaternion representing the axis-angle rotation.
     * @note The axis is normalized before constructing the quaternion.
     * @warning Triggers Castle's assertion/error path when `axis` is the zero
     * vector because normalization is required.
     */
    static quaternion from_axis_angle(CASTLE_CONST vector<T, 3U>& axis, T radians) CASTLE_NOEXCEPT
    {
        CASTLE_CONST vector<T, 3U> normalized_axis = axis.normalized();
        CASTLE_CONST T half_angle = static_cast<T>(radians * static_cast<T>(0.5));
        CASTLE_CONST T sine = castle::math::sin(half_angle);
        CASTLE_CONST T cosine = castle::math::cos(half_angle);
        return quaternion(
            cosine,
            static_cast<T>(normalized_axis[0U] * sine),
            static_cast<T>(normalized_axis[1U] * sine),
            static_cast<T>(normalized_axis[2U] * sine));
    }

    /**
     * @brief Builds a quaternion from an axis-angle rotation in degrees.
     * @param axis Rotation axis.
     * @param degrees Rotation angle in degrees.
     * @return Unit quaternion representing the axis-angle rotation.
     * @note Internally converts degrees to radians and delegates to
     * `from_axis_angle()`.
     * @warning Triggers Castle's assertion/error path when `axis` is the zero
     * vector because normalization is required.
     */
    static quaternion from_axis_angle_degrees(CASTLE_CONST vector<T, 3U>& axis, T degrees) CASTLE_NOEXCEPT
    {
        return from_axis_angle(axis, degrees_to_radians(degrees));
    }

    /**
     * @brief Builds a quaternion from XYZ Euler angles in radians.
     * @param x_radians Rotation about the X axis.
     * @param y_radians Rotation about the Y axis.
     * @param z_radians Rotation about the Z axis.
     * @return Quaternion equivalent to applying X, then Y, then Z rotations to
     * a column vector.
     * @note The closed-form coefficients expand the same XYZ order used by
     * `castle::math::rotation_xyz()`.
     */
    static quaternion from_euler_xyz(T x_radians, T y_radians, T z_radians) CASTLE_NOEXCEPT
    {
        CASTLE_CONST T hx = static_cast<T>(x_radians * static_cast<T>(0.5));
        CASTLE_CONST T hy = static_cast<T>(y_radians * static_cast<T>(0.5));
        CASTLE_CONST T hz = static_cast<T>(z_radians * static_cast<T>(0.5));
        CASTLE_CONST T sx = castle::math::sin(hx);
        CASTLE_CONST T cx = castle::math::cos(hx);
        CASTLE_CONST T sy = castle::math::sin(hy);
        CASTLE_CONST T cy = castle::math::cos(hy);
        CASTLE_CONST T sz = castle::math::sin(hz);
        CASTLE_CONST T cz = castle::math::cos(hz);

        return quaternion(
            static_cast<T>(cx * cy * cz + sx * sy * sz),
            static_cast<T>(sx * cy * cz - cx * sy * sz),
            static_cast<T>(cx * sy * cz + sx * cy * sz),
            static_cast<T>(cx * cy * sz - sx * sy * cz));
    }

private:
    T w_;
    T x_;
    T y_;
    T z_;
};

} // namespace math
} // namespace castle

#endif
