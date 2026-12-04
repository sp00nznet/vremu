// Tiny yaw/pitch math for vremu. OpenVR convention: right-handed, +Y up, -Z forward.
// Yaw turns about +Y (positive = turn left), pitch about +X (positive = look up).
#pragma once
#include <cmath>

struct V3 { double x, y, z; };
struct Q4 { double w, x, y, z; };

inline V3 add(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 sub(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }

// R = Ry(yaw) * Rx(pitch), applied to v.
inline V3 rotate(double yaw, double pitch, V3 v) {
    double cp = std::cos(pitch), sp = std::sin(pitch), cy = std::cos(yaw), sy = std::sin(yaw);
    V3 p{v.x, v.y * cp - v.z * sp, v.y * sp + v.z * cp};
    return {p.x * cy + p.z * sy, p.y, -p.x * sy + p.z * cy};
}

// Same rotation as a quaternion: q_yaw * q_pitch.
inline Q4 quat(double yaw, double pitch) {
    double cy = std::cos(yaw / 2), sy = std::sin(yaw / 2), cp = std::cos(pitch / 2), sp = std::sin(pitch / 2);
    return {cy * cp, cy * sp, sy * cp, -sy * sp};
}

// Yaw/pitch that point -Z along dir.
inline void aim(V3 dir, double &yaw, double &pitch) {
    double len = std::sqrt(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
    if (len < 1e-9) return;
    yaw = std::atan2(-dir.x, -dir.z);
    pitch = std::asin(dir.y / len);
}
