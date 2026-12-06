#include "clothsim.h"

#include <algorithm>
#include <cmath>

namespace tissuepull
{

static double smoothstep(double a, double b, double x)
{
    const double t = std::clamp((x - a) / ((b - a) == 0.0 ? 1e-6 : (b - a)), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

namespace
{
struct Mulberry32
{
    uint32_t a;
    double operator()()
    {
        a += 0x6D2B79F5u;
        uint32_t t = a;
        t = (t ^ (t >> 15)) * (1u | t);
        t = (t + ((t ^ (t >> 7)) * (61u | t))) ^ t;
        return double(t ^ (t >> 14)) / 4294967296.0;
    }
};
}

ClothSim::ClothSim(const SimParams &params, double wx, double wy, double ww, double wh, double tx, double ty)
    : m_p(params)
{
    const SimParams &P = m_p;
    winX = wx;
    winY = wy;
    winW = std::max(ww, 1.0);
    winH = std::max(wh, 1.0);
    targetX = tx;
    targetY = ty;
    holeR = P.hole;

    cols = std::max(4, P.res);
    hx = winW / (cols - 1);
    rows = std::max(4, int(std::lround(winH / hx)) + 1);
    hy = winH / (rows - 1);
    N = cols * rows;

    const double rh = P.hole;
    const double nx = std::clamp(tx, wx, wx + winW), ny = std::clamp(ty, wy, wy + winH);
    const double ax = nx + (wx + winW / 2 - nx) * P.inset, ay = ny + (wy + winH / 2 - ny) * P.inset;
    pinchX = ax;
    pinchY = ay;
    // lengths scale with the window; windows above the cap are simulated smaller, scaled about the pinch
    const double full = std::sqrt(winW * winH) / std::sqrt(900.0 * 580.0);
    const double scale = std::min(full, P.maxSheet);
    shrink = scale / full;
    const double lift = P.lift * scale, grav = P.gravity * scale;
    const double pinchR = std::max(P.pinch * scale, 0.6 * std::max(hx, hy) * shrink);

    m_X.assign(size_t(N) * 3, 0.f);
    m_V.assign(size_t(N) * 3, 0.f);
    m_Wm.assign(N, 1.f);
    m_Dr.assign(N, 0.f);
    m_OX.assign(N, 0.f);
    m_OY.assign(N, 0.f);
    std::vector<float> vrest(size_t(N) * 3, 0.f);
    for (int j = 0; j < rows; j++) {
        for (int i = 0; i < cols; i++) {
            const int k = j * cols + i;
            vrest[k * 3] = float(ax + (wx + i * hx - ax) * shrink);
            vrest[k * 3 + 1] = float(ay + (wy + j * hy - ay) * shrink);
        }
    }
    Mulberry32 rnd{12345};
    int pinned = 0, nearest = 0;
    double dmax = 0, nd = 1e30;
    for (int k = 0; k < N; k++) {
        const int k3 = k * 3;
        m_X[k3] = vrest[k3];
        m_X[k3 + 1] = vrest[k3 + 1];
        m_X[k3 + 2] = float(rnd() * 0.05);
        const double d = std::hypot(m_X[k3] - ax, m_X[k3 + 1] - ay);
        m_Dr[k] = float(d);
        dmax = std::max(dmax, d);
        if (d < nd) {
            nd = d;
            nearest = k;
        }
        m_OX[k] = float(m_X[k3] - ax);
        m_OY[k] = float(m_X[k3 + 1] - ay);
        if (d <= pinchR) {
            m_Wm[k] = 0.f;
            pinned++;
        }
    }
    if (!pinned) {
        m_Wm[nearest] = 0.f;
    }
    m_V = m_X;

    // structural, shear and skip-one bending, solved near-to-far from the pinch
    m_F = std::max(2, P.frames);
    m_S = std::max(1, P.steps);
    const int total = m_F * m_S;
    auto perStep = [total](double k) { // tuned at 960 steps
        return 1.0 - std::pow(1.0 - k, 960.0 / total);
    };
    const float kShear = float(perStep(0.3)), kBend = float(perStep(0.002 + 0.25 * P.bend * P.bend));
    struct C
    {
        uint32_t a, b;
        float k;
    };
    std::vector<C> list;
    list.reserve(size_t(N) * 6);
    for (int j = 0; j < rows; j++) {
        for (int i = 0; i < cols; i++) {
            const uint32_t k = j * cols + i;
            if (i + 1 < cols) {
                list.push_back({k, k + 1, 1.f});
            }
            if (j + 1 < rows) {
                list.push_back({k, k + cols, 1.f});
            }
            if (i + 1 < cols && j + 1 < rows) {
                list.push_back({k, k + cols + 1, kShear});
                list.push_back({k + 1, k + cols, kShear});
            }
            if (i + 2 < cols) {
                list.push_back({k, k + 2, kBend});
            }
            if (j + 2 < rows) {
                list.push_back({k, k + 2 * cols, kBend});
            }
        }
    }
    std::stable_sort(list.begin(), list.end(), [this](const C &p, const C &q) {
        return std::min(m_Dr[p.a], m_Dr[p.b]) < std::min(m_Dr[q.a], m_Dr[q.b]);
    });
    m_CA.clear(), m_CB.clear(), m_CL.clear(), m_CKA.clear(), m_CKB.clear();
    for (const C &c : list) {
        const float wa = m_Wm[c.a], wb = m_Wm[c.b];
        if (wa + wb == 0.f) {
            continue;
        }
        m_CA.push_back(c.a * 3);
        m_CB.push_back(c.b * 3);
        m_CL.push_back(float(std::hypot(vrest[c.b * 3] - vrest[c.a * 3], vrest[c.b * 3 + 1] - vrest[c.a * 3 + 1])));
        m_CKA.push_back(c.k * wa / (wa + wb));
        m_CKB.push_back(c.k * wb / (wa + wb));
    }

    // hand path: an arc over to the hole, then straight down
    {
        const double depth = dmax * P.slack + 4 * rh + 60;
        const double b0[3] = {ax, ay, 0}, b3[3] = {tx, ty, 0}, h = lift * 4.0 / 3.0;
        double b1[3], b2[3];
        if (lift > 0.5) {
            b1[0] = ax + (tx - ax) * 0.12, b1[1] = ay + (ty - ay) * 0.12, b1[2] = h;
            b2[0] = tx + (ax - tx) * 0.06, b2[1] = ty + (ay - ty) * 0.06, b2[2] = h;
        } else {
            b1[0] = ax + (tx - ax) / 3, b1[1] = ay + (ty - ay) / 3, b1[2] = 0;
            b2[0] = ax + (tx - ax) * 2 / 3, b2[1] = ay + (ty - ay) * 2 / 3, b2[2] = 0;
        }
        m_path.clear();
        for (int i = 0; i <= 160; i++) {
            const double u = i / 160.0, v = 1 - u, c0 = v * v * v, c1 = 3 * v * v * u, c2 = 3 * v * u * u, c3 = u * u * u;
            for (int a = 0; a < 3; a++) {
                m_path.push_back(float(c0 * b0[a] + c1 * b1[a] + c2 * b2[a] + c3 * b3[a]));
            }
        }
        for (int i = 1; i <= 40; i++) {
            m_path.push_back(float(tx));
            m_path.push_back(float(ty));
            m_path.push_back(float(-depth * i / 40));
        }
        const size_t n = m_path.size() / 3;
        m_len.assign(n, 0.0);
        for (size_t i = 1; i < n; i++) {
            const double dx = m_path[i * 3] - m_path[i * 3 - 3], dy = m_path[i * 3 + 1] - m_path[i * 3 - 2], dz = m_path[i * 3 + 2] - m_path[i * 3 - 1];
            m_len[i] = m_len[i - 1] + std::sqrt(dx * dx + dy * dy + dz * dz);
        }
        m_pathTotal = m_len.back();
        tauArrive = std::pow(m_len[160] / std::max(m_pathTotal, 1e-6), 1.0 / P.accel);
    }
    shrinkT = std::min(0.35, 0.85 * tauArrive);

    const double dt = 1.0 / total;
    m_damp = float(std::exp(-P.drag * dt));
    m_gdt2 = float(grav * dt * dt);
    m_keep = float(1.0 - P.grip);
    m_tentK = float(std::sqrt(1 + P.tent * P.tent) - P.tent);
    m_sqMin = float(std::min(0.3, 0.45 * rh / std::max(pinchR, 1.0)));

    m_frames.assign(size_t(m_F + 1) * size_t(N) * 3, 0);
    pack(0);
    m_ready.store(1, std::memory_order_release);
}

void ClothSim::pack(int f)
{
    int16_t *out = m_frames.data() + size_t(f) * size_t(N) * 3;
    for (size_t i = 0, n = size_t(N) * 3; i < n; i++) {
        out[i] = int16_t(std::clamp(std::lround(m_X[i] * kQuant), -32767L, 32767L));
    }
}

void ClothSim::pathAt(double s, float out[3]) const
{
    s = std::clamp(s, 0.0, m_pathTotal);
    size_t lo = 0, hi = m_len.size() - 1;
    while (hi - lo > 1) {
        const size_t m = (lo + hi) >> 1;
        if (m_len[m] <= s) {
            lo = m;
        } else {
            hi = m;
        }
    }
    const double d = m_len[hi] - m_len[lo];
    const double u = (s - m_len[lo]) / (d == 0.0 ? 1.0 : d);
    for (int a = 0; a < 3; a++) {
        out[a] = float(m_path[lo * 3 + a] + (m_path[hi * 3 + a] - m_path[lo * 3 + a]) * u);
    }
}

void ClothSim::run(std::stop_token stop)
{
    while (m_f < m_F && !stop.stop_requested()) {
        stepFrame();
        pack(m_f);
        m_ready.store(m_f + 1, std::memory_order_release);
    }
}

void ClothSim::stepFrame()
{
    const SimParams &P = m_p;
    float *X = m_X.data(), *V = m_V.data();
    const float *Wm = m_Wm.data();
    const float Tx = float(targetX), Ty = float(targetY);
    const float rh = float(P.hole), rh2 = rh * rh, rp = rh * 0.85f;
    const size_t nc = m_CA.size();
    m_f++;
    for (int s = 1; s <= m_S; s++) {
        const double tau = double((m_f - 1) * m_S + s) / double(m_F * m_S);
        float hand[3];
        pathAt(m_pathTotal * std::pow(tau, P.accel), hand);
        const float handX = hand[0], handY = hand[1], handZ = hand[2];
        const float sq = float(1.0 - (1.0 - m_sqMin) * smoothstep(0, 0.15, tau));
        for (int k = 0, k3 = 0; k < N; k++, k3 += 3) {
            if (Wm[k] == 0.f) {
                X[k3] = handX + m_OX[k] * sq;
                X[k3 + 1] = handY + m_OY[k] * sq;
                X[k3 + 2] = handZ;
                V[k3] = X[k3];
                V[k3 + 1] = X[k3 + 1];
                V[k3 + 2] = X[k3 + 2];
                continue;
            }
            const float vx = (X[k3] - V[k3]) * m_damp, vy = (X[k3 + 1] - V[k3 + 1]) * m_damp, vz = (X[k3 + 2] - V[k3 + 2]) * m_damp;
            V[k3] = X[k3];
            V[k3 + 1] = X[k3 + 1];
            V[k3 + 2] = X[k3 + 2];
            X[k3] += vx;
            X[k3 + 1] += vy;
            X[k3 + 2] += vz - m_gdt2;
        }
        const uint32_t *CA = m_CA.data(), *CB = m_CB.data();
        const float *CL = m_CL.data(), *CKA = m_CKA.data(), *CKB = m_CKB.data();
        for (size_t c = 0; c < nc; c++) {
            const uint32_t a = CA[c], b = CB[c];
            const float dx = X[b] - X[a], dy = X[b + 1] - X[a + 1], dz = X[b + 2] - X[a + 2];
            const float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 < 1e-12f) {
                continue;
            }
            const float f = 1.f - CL[c] / std::sqrt(d2);
            const float fa = CKA[c] * f, fb = CKB[c] * f;
            X[a] += fa * dx;
            X[a + 1] += fa * dy;
            X[a + 2] += fa * dz;
            X[b] -= fb * dx;
            X[b + 1] -= fb * dy;
            X[b + 2] -= fb * dz;
        }
        // the desktop can only be crossed inside the hole
        for (int k = 0, k3 = 0; k < N; k++, k3 += 3) {
            if (Wm[k] == 0.f) {
                continue;
            }
            float z = X[k3 + 2];
            if (z < 0.f) {
                const float pz = V[k3 + 2];
                if (pz >= 0.f) {
                    const float fz = pz / (pz - z);
                    const float cx = V[k3] + (X[k3] - V[k3]) * fz - Tx, cy = V[k3 + 1] + (X[k3 + 1] - V[k3 + 1]) * fz - Ty;
                    if (cx * cx + cy * cy > rh2) {
                        X[k3 + 2] = z = 0.f;
                    }
                }
                if (z < 0.f) {
                    const float dx = X[k3] - Tx, dy = X[k3 + 1] - Ty, r2 = dx * dx + dy * dy;
                    if (r2 > rp * rp) {
                        const float s2 = rp / std::sqrt(r2);
                        X[k3] = Tx + dx * s2;
                        X[k3 + 1] = Ty + dy * s2;
                    }
                }
            }
            if (z <= 0.3f && V[k3 + 2] <= 0.3f) {
                const float dx = X[k3] - Tx, dy = X[k3 + 1] - Ty;
                if (dx * dx + dy * dy > rh2) { // desk grip
                    X[k3] = V[k3] + (X[k3] - V[k3]) * m_keep;
                    X[k3 + 1] = V[k3 + 1] + (X[k3 + 1] - V[k3 + 1]) * m_keep;
                }
            }
        }
        // tethers: each point stays within its rest distance of the hand, measured through the hole once below
        const bool below = handZ < 0.f;
        const float Lb = below ? std::sqrt((handX - Tx) * (handX - Tx) + (handY - Ty) * (handY - Ty) + handZ * handZ) : 0.f;
        const float slack = float(P.slack);
        for (int k = 0, k3 = 0; k < N; k++, k3 += 3) {
            if (Wm[k] == 0.f) {
                continue;
            }
            const float lim = m_Dr[k] * slack;
            if (below && X[k3 + 2] >= 0.f) {
                const float allow = lim - Lb;
                if (allow > 0.f) {
                    const float dx = X[k3] - Tx, dy = X[k3 + 1] - Ty, dz = X[k3 + 2], r = std::sqrt(dx * dx + dy * dy + dz * dz);
                    if (r > allow) {
                        const float s2 = allow / r;
                        X[k3] = Tx + dx * s2;
                        X[k3 + 1] = Ty + dy * s2;
                        X[k3 + 2] = dz * s2;
                    }
                } else {
                    const float u = std::min(-allow, Lb) / (Lb == 0.f ? 1.f : Lb);
                    X[k3] = Tx + (handX - Tx) * u;
                    X[k3 + 1] = Ty + (handY - Ty) * u;
                    X[k3 + 2] = handZ * u;
                }
            } else {
                const float dx = X[k3] - handX, dy = X[k3 + 1] - handY, dz = X[k3 + 2] - handZ;
                const float r = std::sqrt(dx * dx + dy * dy + dz * dz);
                const float z = X[k3 + 2], rxy = std::sqrt(dx * dx + dy * dy);
                if (z <= 0.3f && lim > handZ) {
                    // on the desk: slopes down from the hand, then runs along the desk
                    const float allow = lim - handZ * m_tentK;
                    if (rxy > allow) {
                        const float s2 = allow / rxy;
                        X[k3] = handX + dx * s2;
                        X[k3 + 1] = handY + dy * s2;
                    }
                } else if (r > lim) {
                    const float s2 = lim / r;
                    X[k3] = handX + dx * s2;
                    X[k3 + 1] = handY + dy * s2;
                    X[k3 + 2] = handZ + dz * s2;
                }
            }
        }
    }
}

} // namespace tissuepull
