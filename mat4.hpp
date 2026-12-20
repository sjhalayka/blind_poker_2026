// Minimal column-major 4x4 matrix helpers that reproduce the fixed-function
// calls used by the original game (glTranslatef, glRotatef, glScalef,
// gluPerspective, gluLookAt).
#pragma once

#include <cmath>
#include <cstring>

struct Mat4 {
    float m[16];

    static Mat4 identity() {
        Mat4 r;
        std::memset(r.m, 0, sizeof(r.m));
        r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0f;
        return r;
    }

    Mat4 operator*(const Mat4& b) const {
        Mat4 r;
        for (int c = 0; c < 4; ++c)
            for (int rr = 0; rr < 4; ++rr) {
                float s = 0.0f;
                for (int k = 0; k < 4; ++k) s += m[k * 4 + rr] * b.m[c * 4 + k];
                r.m[c * 4 + rr] = s;
            }
        return r;
    }

    static Mat4 translation(float x, float y, float z) {
        Mat4 r = identity();
        r.m[12] = x; r.m[13] = y; r.m[14] = z;
        return r;
    }

    static Mat4 scaling(float x, float y, float z) {
        Mat4 r = identity();
        r.m[0] = x; r.m[5] = y; r.m[10] = z;
        return r;
    }

    // Same convention as glRotatef: angle in degrees, arbitrary axis.
    static Mat4 rotation(float deg, float x, float y, float z) {
        Mat4 r = identity();
        float len = std::sqrt(x * x + y * y + z * z);
        if (len == 0.0f) return r;
        x /= len; y /= len; z /= len;
        float a = deg * 3.14159265358979323846f / 180.0f;
        float c = std::cos(a), s = std::sin(a), t = 1.0f - c;
        r.m[0] = x * x * t + c;     r.m[4] = x * y * t - z * s; r.m[8]  = x * z * t + y * s;
        r.m[1] = y * x * t + z * s; r.m[5] = y * y * t + c;     r.m[9]  = y * z * t - x * s;
        r.m[2] = x * z * t - y * s; r.m[6] = y * z * t + x * s; r.m[10] = z * z * t + c;
        return r;
    }

    static Mat4 perspective(double fovyDeg, double aspect, double zNear, double zFar) {
        Mat4 r;
        std::memset(r.m, 0, sizeof(r.m));
        double f = 1.0 / std::tan(fovyDeg * 3.14159265358979323846 / 360.0);
        r.m[0] = (float)(f / aspect);
        r.m[5] = (float)f;
        r.m[10] = (float)((zFar + zNear) / (zNear - zFar));
        r.m[11] = -1.0f;
        r.m[14] = (float)((2.0 * zFar * zNear) / (zNear - zFar));
        return r;
    }

    // Same as glOrtho.
    static Mat4 ortho(float l, float r, float b, float t, float n, float f) {
        Mat4 m = identity();
        m.m[0] = 2.0f / (r - l);
        m.m[5] = 2.0f / (t - b);
        m.m[10] = -2.0f / (f - n);
        m.m[12] = -(r + l) / (r - l);
        m.m[13] = -(t + b) / (t - b);
        m.m[14] = -(f + n) / (f - n);
        return m;
    }

    static Mat4 lookAt(float ex, float ey, float ez, float cx, float cy, float cz,
                       float ux, float uy, float uz) {
        float fx = cx - ex, fy = cy - ey, fz = cz - ez;
        float fl = std::sqrt(fx * fx + fy * fy + fz * fz);
        fx /= fl; fy /= fl; fz /= fl;
        // s = f x up
        float sx = fy * uz - fz * uy, sy = fz * ux - fx * uz, sz = fx * uy - fy * ux;
        float sl = std::sqrt(sx * sx + sy * sy + sz * sz);
        sx /= sl; sy /= sl; sz /= sl;
        // u = s x f
        float vx = sy * fz - sz * fy, vy = sz * fx - sx * fz, vz = sx * fy - sy * fx;
        Mat4 r = identity();
        r.m[0] = sx;  r.m[4] = sy;  r.m[8]  = sz;
        r.m[1] = vx;  r.m[5] = vy;  r.m[9]  = vz;
        r.m[2] = -fx; r.m[6] = -fy; r.m[10] = -fz;
        return r * translation(-ex, -ey, -ez);
    }
};
