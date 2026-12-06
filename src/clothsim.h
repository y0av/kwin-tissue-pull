#pragma once

// Position-based cloth: a window pinched and pulled through a hole.
// run() may be called on another thread; snapshots [0, ready()) can be read meanwhile.

#include <atomic>
#include <cstdint>
#include <stop_token>
#include <vector>

namespace tissuepull
{

struct SimParams
{
    double inset = 0.12;
    double pinch = 30;
    double lift = 130;
    double tent = 1.0;
    double accel = 1.2;
    double hole = 15;
    double slack = 1.02;
    double maxSheet = 1.4;
    int res = 32;
    int frames = 48;
    int steps = 5;
    double bend = 0.3;
    double gravity = 20000;
    double grip = 0.6;
    double drag = 2;
};

class ClothSim
{
public:
    ClothSim(const SimParams &params, double wx, double wy, double ww, double wh, double tx, double ty);

    void run(std::stop_token stop = {});

    int ready() const
    {
        return m_ready.load(std::memory_order_acquire);
    }
    int steps() const
    {
        return m_F;
    }
    const int16_t *snapshot(int i) const
    {
        return m_frames.data() + size_t(i) * size_t(N) * 3;
    }
    static constexpr float kQuant = 4.0f; // quarter pixels

    int cols = 0, rows = 0, N = 0;
    double winX = 0, winY = 0, winW = 0, winH = 0, hx = 1, hy = 1;
    double targetX = 0, targetY = 0, holeR = 15;
    double pinchX = 0, pinchY = 0;
    double tauArrive = 1; // progress at which the hand reaches the hole
    double shrink = 1; // simulated sheet size / real window size
    double shrinkT = 0.35;

private:
    void stepFrame();
    void pathAt(double s, float out[3]) const;
    void pack(int f);

    SimParams m_p;
    int m_F = 48, m_S = 5;
    std::vector<float> m_X, m_V, m_Wm, m_Dr, m_OX, m_OY;
    std::vector<uint32_t> m_CA, m_CB;
    std::vector<float> m_CL, m_CKA, m_CKB;
    std::vector<float> m_path;
    std::vector<double> m_len;
    double m_pathTotal = 0;
    float m_damp = 1, m_gdt2 = 0, m_keep = 0, m_tentK = 0, m_sqMin = 0.3f;
    int m_f = 0;
    std::vector<int16_t> m_frames;
    std::atomic<int> m_ready{0};
};

} // namespace tissuepull
