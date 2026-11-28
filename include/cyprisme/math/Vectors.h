#pragma once

#include <cmath>
#include <cstdint>

namespace cyprisme {

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;

    [[nodiscard]] constexpr Vec2 operator+(const Vec2& rhs) const noexcept {
        return {x + rhs.x, y + rhs.y};
    }
    [[nodiscard]] constexpr Vec2 operator-(const Vec2& rhs) const noexcept {
        return {x - rhs.x, y - rhs.y};
    }
    [[nodiscard]] constexpr Vec2 operator*(float s) const noexcept {
        return {x * s, y * s};
    }
    [[nodiscard]] constexpr Vec2 operator/(float s) const noexcept {
        return {x / s, y / s};
    }
    [[nodiscard]] constexpr bool operator==(const Vec2&) const noexcept = default;
};

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    [[nodiscard]] constexpr Vec3 operator+(const Vec3& rhs) const noexcept {
        return {x + rhs.x, y + rhs.y, z + rhs.z};
    }
    [[nodiscard]] constexpr Vec3 operator-(const Vec3& rhs) const noexcept {
        return {x - rhs.x, y - rhs.y, z - rhs.z};
    }
    [[nodiscard]] constexpr Vec3 operator-() const noexcept {
        return {-x, -y, -z};
    }
    [[nodiscard]] constexpr Vec3 operator*(float s) const noexcept {
        return {x * s, y * s, z * s};
    }
    [[nodiscard]] constexpr Vec3 operator*(const Vec3& rhs) const noexcept {
        return {x * rhs.x, y * rhs.y, z * rhs.z};
    }
    [[nodiscard]] constexpr Vec3 operator/(float s) const noexcept {
        return {x / s, y / s, z / s};
    }
    constexpr Vec3& operator+=(const Vec3& rhs) noexcept {
        x += rhs.x;
        y += rhs.y;
        z += rhs.z;
        return *this;
    }
    constexpr Vec3& operator-=(const Vec3& rhs) noexcept {
        x -= rhs.x;
        y -= rhs.y;
        z -= rhs.z;
        return *this;
    }
    constexpr Vec3& operator*=(float s) noexcept {
        x *= s;
        y *= s;
        z *= s;
        return *this;
    }
    [[nodiscard]] constexpr bool operator==(const Vec3&) const noexcept = default;
};

struct Vec3d {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;

    [[nodiscard]] constexpr Vec3d operator+(const Vec3d& rhs) const noexcept {
        return {x + rhs.x, y + rhs.y, z + rhs.z};
    }
    [[nodiscard]] constexpr Vec3d operator-(const Vec3d& rhs) const noexcept {
        return {x - rhs.x, y - rhs.y, z - rhs.z};
    }
    [[nodiscard]] constexpr Vec3d operator-() const noexcept {
        return {-x, -y, -z};
    }
    [[nodiscard]] constexpr Vec3d operator*(double s) const noexcept {
        return {x * s, y * s, z * s};
    }
    [[nodiscard]] constexpr Vec3d operator/(double s) const noexcept {
        return {x / s, y / s, z / s};
    }
    [[nodiscard]] constexpr bool operator==(const Vec3d&) const noexcept = default;
};

struct Vec4 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;

    [[nodiscard]] constexpr Vec4 operator+(const Vec4& rhs) const noexcept {
        return {x + rhs.x, y + rhs.y, z + rhs.z, w + rhs.w};
    }
    [[nodiscard]] constexpr Vec4 operator-(const Vec4& rhs) const noexcept {
        return {x - rhs.x, y - rhs.y, z - rhs.z, w - rhs.w};
    }
    [[nodiscard]] constexpr Vec4 operator*(float s) const noexcept {
        return {x * s, y * s, z * s, w * s};
    }
    [[nodiscard]] constexpr bool operator==(const Vec4&) const noexcept = default;
};

struct Quat {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 1.0f;

    [[nodiscard]] static constexpr Quat identity() noexcept {
        return {0.0f, 0.0f, 0.0f, 1.0f};
    }

    [[nodiscard]] constexpr bool operator==(const Quat&) const noexcept = default;
};

/// Column-major 4x4 float matrix (m[col * 4 + row]).
struct Mat4 {
    float m[16] = {
        1.0f, 0.0f, 0.0f, 0.0f, // col 0
        0.0f, 1.0f, 0.0f, 0.0f, // col 1
        0.0f, 0.0f, 1.0f, 0.0f, // col 2
        0.0f, 0.0f, 0.0f, 1.0f, // col 3
    };

    [[nodiscard]] static constexpr Mat4 identity() noexcept {
        return Mat4{};
    }

    [[nodiscard]] static constexpr Mat4 translation(const Vec3& t) noexcept {
        Mat4 r{};
        r.m[12] = t.x;
        r.m[13] = t.y;
        r.m[14] = t.z;
        return r;
    }

    [[nodiscard]] static constexpr Mat4 scale(const Vec3& s) noexcept {
        Mat4 r{};
        r.m[0] = s.x;
        r.m[5] = s.y;
        r.m[10] = s.z;
        return r;
    }

    [[nodiscard]] constexpr float& at(int col, int row) noexcept {
        return m[col * 4 + row];
    }

    [[nodiscard]] constexpr float at(int col, int row) const noexcept {
        return m[col * 4 + row];
    }
};

/// Column-major 4x4 double matrix for LWC scene transforms (m[col * 4 + row]).
struct Mat4d {
    double m[16] = {
        1.0, 0.0, 0.0, 0.0,
        0.0, 1.0, 0.0, 0.0,
        0.0, 0.0, 1.0, 0.0,
        0.0, 0.0, 0.0, 1.0,
    };

    [[nodiscard]] static constexpr Mat4d identity() noexcept {
        return Mat4d{};
    }

    [[nodiscard]] static constexpr Mat4d translation(const Vec3d& t) noexcept {
        Mat4d r{};
        r.m[12] = t.x;
        r.m[13] = t.y;
        r.m[14] = t.z;
        return r;
    }

    [[nodiscard]] constexpr double& at(int col, int row) noexcept {
        return m[col * 4 + row];
    }

    [[nodiscard]] constexpr double at(int col, int row) const noexcept {
        return m[col * 4 + row];
    }
};

[[nodiscard]] constexpr float dot(const Vec2& a, const Vec2& b) noexcept {
    return a.x * b.x + a.y * b.y;
}

[[nodiscard]] constexpr float dot(const Vec3& a, const Vec3& b) noexcept {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

[[nodiscard]] constexpr double dot(const Vec3d& a, const Vec3d& b) noexcept {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

[[nodiscard]] constexpr Vec3 cross(const Vec3& a, const Vec3& b) noexcept {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

[[nodiscard]] constexpr Vec3d cross(const Vec3d& a, const Vec3d& b) noexcept {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

[[nodiscard]] constexpr float lengthSq(const Vec3& v) noexcept {
    return dot(v, v);
}

[[nodiscard]] inline float length(const Vec3& v) noexcept {
    return std::sqrt(lengthSq(v));
}

[[nodiscard]] inline double length(const Vec3d& v) noexcept {
    return std::sqrt(dot(v, v));
}

[[nodiscard]] inline Vec3 normalizeSafe(const Vec3& v,
                                        const Vec3& fallback = {0.0f, 1.0f, 0.0f}) noexcept {
    const float lenSq = lengthSq(v);
    if (lenSq <= 1e-20f || !std::isfinite(lenSq)) {
        return fallback;
    }
    const float invLen = 1.0f / std::sqrt(lenSq);
    return {v.x * invLen, v.y * invLen, v.z * invLen};
}

[[nodiscard]] inline Quat normalizeQuat(const Quat& q) noexcept {
    const float lenSq = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    if (lenSq <= 1e-20f || !std::isfinite(lenSq)) {
        return Quat::identity();
    }
    const float invLen = 1.0f / std::sqrt(lenSq);
    return {q.x * invLen, q.y * invLen, q.z * invLen, q.w * invLen};
}

[[nodiscard]] inline Mat4 mat4FromTrs(const Vec3& t, const Quat& qIn, const Vec3& s) noexcept {
    const Quat q = normalizeQuat(qIn);
    const float xx = q.x * q.x;
    const float yy = q.y * q.y;
    const float zz = q.z * q.z;
    const float xy = q.x * q.y;
    const float xz = q.x * q.z;
    const float yz = q.y * q.z;
    const float wx = q.w * q.x;
    const float wy = q.w * q.y;
    const float wz = q.w * q.z;

    Mat4 r{};
    r.m[0] = (1.0f - 2.0f * (yy + zz)) * s.x;
    r.m[1] = (2.0f * (xy + wz)) * s.x;
    r.m[2] = (2.0f * (xz - wy)) * s.x;
    r.m[3] = 0.0f;

    r.m[4] = (2.0f * (xy - wz)) * s.y;
    r.m[5] = (1.0f - 2.0f * (xx + zz)) * s.y;
    r.m[6] = (2.0f * (yz + wx)) * s.y;
    r.m[7] = 0.0f;

    r.m[8] = (2.0f * (xz + wy)) * s.z;
    r.m[9] = (2.0f * (yz - wx)) * s.z;
    r.m[10] = (1.0f - 2.0f * (xx + yy)) * s.z;
    r.m[11] = 0.0f;

    r.m[12] = t.x;
    r.m[13] = t.y;
    r.m[14] = t.z;
    r.m[15] = 1.0f;
    return r;
}

[[nodiscard]] constexpr Mat4 multiply(const Mat4& a, const Mat4& b) noexcept {
    Mat4 r{};
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            r.at(col, row) = a.at(0, row) * b.at(col, 0) + a.at(1, row) * b.at(col, 1) +
                             a.at(2, row) * b.at(col, 2) + a.at(3, row) * b.at(col, 3);
        }
    }
    return r;
}

[[nodiscard]] constexpr Mat4d multiply(const Mat4d& a, const Mat4d& b) noexcept {
    Mat4d r{};
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            r.at(col, row) = a.at(0, row) * b.at(col, 0) + a.at(1, row) * b.at(col, 1) +
                             a.at(2, row) * b.at(col, 2) + a.at(3, row) * b.at(col, 3);
        }
    }
    return r;
}

[[nodiscard]] constexpr Vec3 transformPoint(const Mat4& m, const Vec3& p) noexcept {
    return {
        m.m[0] * p.x + m.m[4] * p.y + m.m[8] * p.z + m.m[12],
        m.m[1] * p.x + m.m[5] * p.y + m.m[9] * p.z + m.m[13],
        m.m[2] * p.x + m.m[6] * p.y + m.m[10] * p.z + m.m[14],
    };
}

[[nodiscard]] constexpr Vec3 transformVector(const Mat4& m, const Vec3& v) noexcept {
    return {
        m.m[0] * v.x + m.m[4] * v.y + m.m[8] * v.z,
        m.m[1] * v.x + m.m[5] * v.y + m.m[9] * v.z,
        m.m[2] * v.x + m.m[6] * v.y + m.m[10] * v.z,
    };
}

[[nodiscard]] constexpr Vec3d transformPoint(const Mat4d& m, const Vec3& p) noexcept {
    const double px = static_cast<double>(p.x);
    const double py = static_cast<double>(p.y);
    const double pz = static_cast<double>(p.z);
    return {
        m.m[0] * px + m.m[4] * py + m.m[8] * pz + m.m[12],
        m.m[1] * px + m.m[5] * py + m.m[9] * pz + m.m[13],
        m.m[2] * px + m.m[6] * py + m.m[10] * pz + m.m[14],
    };
}

[[nodiscard]] constexpr Vec3d transformPoint(const Mat4d& m, const Vec3d& p) noexcept {
    return {
        m.m[0] * p.x + m.m[4] * p.y + m.m[8] * p.z + m.m[12],
        m.m[1] * p.x + m.m[5] * p.y + m.m[9] * p.z + m.m[13],
        m.m[2] * p.x + m.m[6] * p.y + m.m[10] * p.z + m.m[14],
    };
}

} // namespace cyprisme
