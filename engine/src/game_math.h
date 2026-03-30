#pragma once
#include <cmath>
#include <cstdint>

struct Vec2 {
    float x, y;
};
struct Vec3 {
    float x, y, z;
};
struct Int3 {
    int32_t x, y, z;
};

struct Ray {
    Vec3 o;
    Vec3 d;
}; // d normalized
struct AABB {
    Vec3 min, max;
};

// Vec3 operators
inline Vec3 operator+(Vec3 a, Vec3 b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
inline Vec3 operator-(Vec3 a, Vec3 b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
inline Vec3 operator*(Vec3 a, float s) {
    return {a.x * s, a.y * s, a.z * s};
}
inline Vec3 operator*(float s, Vec3 a) {
    return {a.x * s, a.y * s, a.z * s};
}
inline Vec3& operator+=(Vec3& a, Vec3 b) {
    a.x += b.x;
    a.y += b.y;
    a.z += b.z;
    return a;
}
inline Vec3& operator-=(Vec3& a, Vec3 b) {
    a.x -= b.x;
    a.y -= b.y;
    a.z -= b.z;
    return a;
}
inline Vec3& operator*=(Vec3& a, float s) {
    a.x *= s;
    a.y *= s;
    a.z *= s;
    return a;
}

// Vec3 functions
inline float dot(Vec3 a, Vec3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
inline float len_sq(Vec3 a) {
    return dot(a, a);
}
inline float len(Vec3 a) {
    return std::sqrt(len_sq(a));
}
inline Vec3 norm(Vec3 a) {
    float l = len(a);
    return (l > 0) ? a * (1.0f / l) : Vec3{0, 0, 0};
}
inline Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

// Vec2 operators
inline Vec2 operator+(Vec2 a, Vec2 b) {
    return {a.x + b.x, a.y + b.y};
}
inline Vec2 operator-(Vec2 a, Vec2 b) {
    return {a.x - b.x, a.y - b.y};
}
inline Vec2 operator*(Vec2 a, float s) {
    return {a.x * s, a.y * s};
}
inline Vec2 operator*(float s, Vec2 a) {
    return {a.x * s, a.y * s};
}

// Int3 operators for chunk coords
inline bool operator==(Int3 a, Int3 b) {
    return a.x == b.x && a.y == b.y && a.z == b.z;
}
inline bool operator!=(Int3 a, Int3 b) {
    return !(a == b);
}
inline Int3 operator+(Int3 a, Int3 b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
inline Int3 operator-(Int3 a, Int3 b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

// AABB functions
inline bool aabb_contains(AABB b, Vec3 p) {
    return p.x >= b.min.x && p.x <= b.max.x && p.y >= b.min.y && p.y <= b.max.y && p.z >= b.min.z &&
           p.z <= b.max.z;
}

inline AABB aabb_expand(AABB b, float margin) {
    return {{b.min.x - margin, b.min.y - margin, b.min.z - margin},
            {b.max.x + margin, b.max.y + margin, b.max.z + margin}};
}

// =========================================================================
// Quaternion type and operations
// =========================================================================

struct Quat {
    float w, x, y, z;
};

// Identity quaternion (no rotation)
inline Quat quat_identity() {
    return {1.0f, 0.0f, 0.0f, 0.0f};
}

// Quaternion from axis-angle rotation
inline Quat quat_from_axis_angle(Vec3 axis, float angle) {
    float half = angle * 0.5f;
    float s = std::sin(half);
    return {std::cos(half), axis.x * s, axis.y * s, axis.z * s};
}

// Quaternion multiplication (composition: a then b)
inline Quat quat_mul(Quat a, Quat b) {
    return {a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
            a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w};
}

// Rotate vector by quaternion: q * v * q^-1
inline Vec3 quat_rotate(Quat q, Vec3 v) {
    // Optimized version of q * v * q^-1
    Vec3 qv = {q.x, q.y, q.z};
    Vec3 uv = cross(qv, v);
    Vec3 uuv = cross(qv, uv);
    return v + (uv * q.w + uuv) * 2.0f;
}

// Normalize quaternion to unit length
inline Quat quat_norm(Quat q) {
    float len = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
    if (len < 0.0001f)
        return quat_identity();
    float inv = 1.0f / len;
    return {q.w * inv, q.x * inv, q.y * inv, q.z * inv};
}

// Conjugate (inverse for unit quaternion)
inline Quat quat_conj(Quat q) {
    return {q.w, -q.x, -q.y, -q.z};
}

// =========================================================================
// 4x4 Matrix (column-major, GPU-compatible)
// =========================================================================

struct Mat4 {
    float m[16]; // column-major: m[col*4 + row]

    float& at(int row, int col) { return m[col * 4 + row]; }
    float at(int row, int col) const { return m[col * 4 + row]; }
};

inline Mat4 mat4_identity() {
    Mat4 r = {};
    r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0f;
    return r;
}

inline Mat4 mat4_mul(const Mat4& a, const Mat4& b) {
    Mat4 r = {};
    for (int col = 0; col < 4; col++)
        for (int row = 0; row < 4; row++) {
            float sum = 0;
            for (int k = 0; k < 4; k++)
                sum += a.m[k * 4 + row] * b.m[col * 4 + k];
            r.m[col * 4 + row] = sum;
        }
    return r;
}

// Look-at view matrix (right-handed, looking down -Z in view space)
inline Mat4 mat4_look_at(Vec3 eye, Vec3 target, Vec3 world_up) {
    Vec3 fwd = norm(target - eye);       // forward (into screen)
    Vec3 right = norm(cross(fwd, world_up));
    Vec3 up = cross(right, fwd);

    Mat4 r = mat4_identity();
    // Row 0: right
    r.at(0, 0) = right.x; r.at(0, 1) = right.y; r.at(0, 2) = right.z;
    // Row 1: up
    r.at(1, 0) = up.x;    r.at(1, 1) = up.y;    r.at(1, 2) = up.z;
    // Row 2: -forward (camera looks down -Z)
    r.at(2, 0) = -fwd.x;  r.at(2, 1) = -fwd.y;  r.at(2, 2) = -fwd.z;
    // Translation
    r.at(0, 3) = -dot(right, eye);
    r.at(1, 3) = -dot(up, eye);
    r.at(2, 3) = dot(fwd, eye);
    return r;
}

// Perspective projection (right-handed, Z maps to [0,1] for Vulkan/D3D12)
inline Mat4 mat4_perspective(float fov_rad, float aspect, float near_z, float far_z) {
    float f = 1.0f / std::tan(fov_rad * 0.5f);
    Mat4 r = {};
    r.at(0, 0) = f / aspect;
    r.at(1, 1) = f;
    r.at(2, 2) = far_z / (near_z - far_z);
    r.at(2, 3) = (near_z * far_z) / (near_z - far_z);
    r.at(3, 2) = -1.0f;
    return r;
}

// Orthographic projection (for ImGui: screen coords → NDC)
inline Mat4 mat4_ortho(float left, float right_val, float bottom, float top, float near_z, float far_z) {
    Mat4 r = {};
    r.at(0, 0) = 2.0f / (right_val - left);
    r.at(1, 1) = 2.0f / (top - bottom);
    r.at(2, 2) = 1.0f / (near_z - far_z);
    r.at(0, 3) = -(right_val + left) / (right_val - left);
    r.at(1, 3) = -(top + bottom) / (top - bottom);
    r.at(2, 3) = near_z / (near_z - far_z);
    r.at(3, 3) = 1.0f;
    return r;
}
