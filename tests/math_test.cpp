// Checks that rotate(), quat() and aim() agree. Run: ctest (or the built math_test binary).
#include "../src/vmath.h"
#include <cassert>
#include <cstdio>

static bool near(double a, double b) { return std::fabs(a - b) < 1e-9; }

// Rotate v by quaternion q (q * v * q^-1).
static V3 qrot(Q4 q, V3 v) {
    V3 u{q.x, q.y, q.z};
    V3 t{2 * (u.y * v.z - u.z * v.y), 2 * (u.z * v.x - u.x * v.z), 2 * (u.x * v.y - u.y * v.x)};
    return {v.x + q.w * t.x + (u.y * t.z - u.z * t.y),
            v.y + q.w * t.y + (u.z * t.x - u.x * t.z),
            v.z + q.w * t.z + (u.x * t.y - u.y * t.x)};
}

int main() {
    const V3 fwd{0, 0, -1};
    V3 up = rotate(0, 0.5, fwd);
    assert(up.y > 0);                                  // +pitch looks up
    V3 left = rotate(0.5, 0, fwd);
    assert(left.x < 0);                                // +yaw turns left
    for (double y = -3; y < 3; y += 0.7)
        for (double p = -1.5; p < 1.5; p += 0.4) {
            V3 a = rotate(y, p, {0.3, -0.2, -1}), b = qrot(quat(y, p), {0.3, -0.2, -1});
            assert(near(a.x, b.x) && near(a.y, b.y) && near(a.z, b.z));
            double ay = 0, ap = 0;
            aim(rotate(y, p, fwd), ay, ap);
            V3 c = rotate(ay, ap, fwd), d = rotate(y, p, fwd);
            assert(near(c.x, d.x) && near(c.y, d.y) && near(c.z, d.z));
        }
    std::puts("PASS math");
}
