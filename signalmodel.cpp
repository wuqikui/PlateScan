#include "signalmodel.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>

namespace scan {
int Grid::pointAt(int order) const
{
    const int row = order / cols();
    return row % 2 ? row * cols() + cols() - 1 - order % cols() : order;
}

Wave pulse(double delaySamples, unsigned seed, double amplitude)
{
    // 固定种子便于复现现场。高斯包络调制余弦，叠加直流偏置和采样噪声。
    std::mt19937 rng(seed);
    std::uniform_int_distribution<int> noise(-160, 160);
    Wave out{};
    for (int i = 0; i < int(out.size()); ++i) {
        const double t = i - 246 - delaySamples;
        const double burst = std::exp(-t*t / 450) * std::cos(2*std::numbers::pi*t / 18);
        out[i] = std::int16_t(std::clamp(300 + noise(rng) + amplitude*burst, -32768., 32767.));
    }
    return out;
}

Wave simulate(int x, int y, int attempt)
{
    // 两个非对称区域让扫查方向和坐标错误在图上容易识别。
    const auto bell = [](double u, double v) { return std::exp(-u*u - v*v); };
    const double lag = 9*bell((x-200)/65., (y-130)/50.)
                     - 7*bell((x-80)/55., (y-60)/45.);
    // 三个固定位置首测信号过弱，补扫后恢复。算法不接触这些真值。
    const bool weak = attempt == 1 && ((x == 60 && y == 40) ||
        (x == 180 && y == 120) || (x == 260 && y == 160));
    return pulse(lag, unsigned(x*10000 + y*10 + attempt), weak ? 100 : 12000);
}

Result analyze(std::span<const std::int16_t, 512> reference,
               std::span<const std::int16_t, 512> signal)
{
    // 两端留出最大移位量，所有候选延迟都用相同数量的样本。
    constexpr int radius = 14, begin = 160, end = 336;
    static_assert(begin >= radius && end + radius <= 512);
    for (auto wave : {reference, signal}) {
        int peak = 0;
        for (auto value : wave)
            peak = std::max(peak, std::abs(int(value)));
        if (peak >= 32760) return {Quality::Clipped};
    }

    std::array<double, 2*radius + 1> scores{};
    for (int lag = -radius; lag <= radius; ++lag) {
        // 去均值的归一化互相关。正延迟表示实测波晚到。
        double a = 0, b = 0, aa = 0, bb = 0, ab = 0;
        for (int i = begin; i < end; ++i) {
            const double x = reference[i], y = signal[i + lag];
            a += x; b += y;
            aa += x*x; bb += y*y; ab += x*y;
        }
        constexpr double n = end - begin;
        aa -= a*a/n;
        bb -= b*b/n;
        if (std::min(aa, bb) < n*500*500) return {Quality::Weak};
        scores[lag + radius] = (ab - a*b/n) / std::sqrt(aa*bb);
    }
    const auto peak = std::max_element(scores.begin(), scores.end());
    const int k = int(peak - scores.begin());
    if (k == 0 || k == 2*radius || *peak < 0.90)
        return {Quality::Uncertain, 0, *peak};
    for (int i = 0; i <= 2*radius; ++i)
        if (std::abs(i-k) > 3 && scores[i] > *peak - 0.04)
            return {Quality::Uncertain, 0, *peak};

    // 相邻三点抛物线插值，平顶峰不做除法。
    const double left = scores[k-1], right = scores[k+1];
    const double curvature = 2*(*peak) - left - right;
    if (curvature < 1e-8) return {Quality::Uncertain, 0, *peak};
    const double fraction = (right - left) / (2*curvature);
    return {Quality::Good, (k - radius + fraction)*sampleNs, *peak};
}
} // namespace scan
