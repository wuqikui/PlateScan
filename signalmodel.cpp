#include "signalmodel.h"
#include "parallel.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>
#include <complex>
#include <numeric>
#include <bit>
#include <limits>

namespace scan {
int Grid::pointAt(int order) const
{
    const int row = order / cols();
    return row % 2 ? row * cols() + cols() - 1 - order % cols() : order;
}

Wave pulse(double delaySamples, unsigned seed, double amplitude, int length)
{
    // 固定种子便于复现现场。高斯包络调制余弦，叠加直流偏置和采样噪声。
    std::mt19937 rng(seed);
    std::uniform_int_distribution<int> noise(-160, 160);
    if ((length != 512 && length != 4096) || !std::isfinite(delaySamples) ||
        !std::isfinite(amplitude) || std::abs(delaySamples) > length) return {};
    Wave out(length);
    for (int i = 0; i < int(out.size()); ++i) {
        const double t = i - (length == 512 ? 246 : 2048) - delaySamples;
        // 长记录采用扫频波包和两个衰减回波，在更长的声时窗口内保留可辨识结构。
        const auto chirp = [](double u) {
            return std::exp(-u*u/95000.) * std::cos(2*std::numbers::pi*u*(.068 + .000065*u));
        };
        const double burst = length == 512
            ? std::exp(-t*t / 450) * std::cos(2*std::numbers::pi*t / 18)
            : chirp(t) + .44*chirp(t-650) - .28*chirp(t+590);
        out[i] = std::int16_t(std::clamp(300 + noise(rng) + amplitude*burst, -32768., 32767.));
    }
    return out;
}

Wave simulate(int x, int y, int attempt, Spec spec, int repeat)
{
    // 两个非对称区域让扫查方向和坐标错误在图上容易识别。
    const auto bell = [](double u, double v) { return std::exp(-u*u - v*v); };
    const double lag = 9*bell((x-200)/65., (y-130)/50.)
                     - 7*bell((x-80)/55., (y-60)/45.);
    // 三个固定位置首测信号过弱，补扫后恢复。算法不接触这些真值。
    const bool weak = attempt == 1 && ((x == 60 && y == 40) ||
        (x == 180 && y == 120) || (x == 260 && y == 160));
    if (!spec.valid() || repeat < 0 || repeat >= spec.repeats) return {};
    const unsigned seed = unsigned(x)*10000u + unsigned(y)*10u + unsigned(attempt) + 3100001u*repeat;
    auto wave = pulse(lag + .02*repeat, seed, weak ? 100 : 12000, spec.length);
    // 只向部分测点注入 32 MHz 窄带干扰。保留低能量样本，检验滤波不会虚构有效点。
    if (spec.interference && attempt == 1 && !weak && (x/5 + y/5)%7 == 0)
        for (int i = 0; i < spec.length; ++i)
            wave[i] += std::int16_t(5600*std::sin(2*std::numbers::pi*.32*i));
    return wave;
}

bool Settings::valid(int length) const
{
    // 先检查各参数范围，随后才做整数加减，避免损坏的输入造成溢出。
    return (length == 512 || length == 4096) && radius >= 1 && radius <= 256 &&
        width >= 32 && width <= length && begin >= radius && begin <= length-width-radius &&
        threshold > 0 && threshold <= 1 && cutoff >= 0 && cutoff < 50;
}

// 系数由基准对象持有，所有工作线程在批次内共享同一个只读实例。
static Series coefficients(double cutoff)
{
    if (cutoff == 0) return {};
    // 65 抽头窗化 sinc，直流增益归一。居中卷积，两端镜像延拓，无相位平移。
    constexpr int half = 32;
    constexpr double pi = std::numbers::pi;
    Series taps(2*half+1);
    const double fc = cutoff/100;
    for (int j = -half; j <= half; ++j) {
        const double sinc = j ? std::sin(2*pi*fc*j)/(pi*j) : 2*fc;
        taps[j+half] = sinc*(.54 + .46*std::cos(pi*j/half));
    }
    const double total = std::accumulate(taps.begin(), taps.end(), 0.);
    for (double &h : taps) h /= total;
    return taps;
}

static Series convolve(Samples wave, const Series &taps)
{
    if (taps.empty()) return {wave.begin(),wave.end()};
    const int half = int(taps.size()/2);
    if (wave.size() <= size_t(half)) return {};
    const int n = int(wave.size());
    Series padded(n+2*half), output(n);
    std::copy(wave.begin(), wave.end(), padded.begin()+half);
    for (int j = 1; j <= half; ++j) {
        padded[half-j] = wave[j];
        padded[half+n-1+j] = wave[n-1-j];
    }
    for (int i = 0; i < n; ++i)
        output[i] = std::inner_product(taps.begin(), taps.end(), padded.data()+i, 0.);
    return output;
}

Series filter(Samples wave, double cutoff)
{
    if (!(cutoff >= 0 && cutoff < 50)) return {};
    return convolve(wave,coefficients(cutoff));
}

Series spectrum(std::span<const double> data)
{
    // 去均值和 Hann 加窗。按窗系数总和校正单边幅度，DC 和 Nyquist 不翻倍。
    const auto n = data.size();
    if (n < 4 || n > 4096 || !std::has_single_bit(n)) return {};
    const double mean = std::accumulate(data.begin(), data.end(), 0.)/n;
    std::vector<std::complex<double>> a(n);
    // 4 到 4096 点的窗函数合计约 64 KiB。只读表不依赖线程退出时的析构。
    static const auto windows = [] {
        std::array<Series,13> table;
        for (size_t k = 2; k < table.size(); ++k) {
            const size_t length = size_t(1) << k;
            table[k].resize(length);
            for (size_t i = 0; i < length; ++i)
                table[k][i] = .5 - .5*std::cos(2*std::numbers::pi*i/(length-1));
        }
        return table;
    }();
    const auto &window = windows[std::countr_zero(n)];
    const double weight = std::accumulate(window.begin(),window.end(),0.);
    for (size_t i = 0; i < n; ++i) a[i] = (data[i]-mean)*window[i];
    // 位反转置换后，从长度 2 的蝶形逐级合并。
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n/2;
        while (j & bit) { j ^= bit; bit /= 2; }
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t m = 2; m <= n; m *= 2) {
        const auto step = std::polar(1., -2*std::numbers::pi/m);
        for (size_t i = 0; i < n; i += m) {
            std::complex<double> w = 1;
            for (size_t j = i; j < i+m/2; ++j) {
                const auto t = w*a[j+m/2];
                a[j+m/2] = a[j]-t;
                a[j] += t;
                w *= step;
            }
        }
    }
    Series amplitude(n/2+1);
    for (size_t k = 0; k <= n/2; ++k)
        amplitude[k] = std::abs(a[k]) * (k && k < n/2 ? 2 : 1) / weight;
    return amplitude;
}

Features features(Samples group, Spec spec)
{
    if (!spec.valid() || group.size() != size_t(spec.length*spec.repeats)) return {};
    // 先按频点累加线性功率，避免不同帧相位相消。相同帧数的归一因子在比值中抵消。
    Series power(spec.length/2+1);
    for (int j = 0; j < spec.repeats; ++j) {
        const auto frame = group.subspan(j*spec.length,spec.length);
        const auto amp = spectrum(Series(frame.begin(),frame.end()));
        for (size_t k = 1; k < amp.size(); ++k)
            power[k] += amp[k]*amp[k]*(k+1 == amp.size() ? 1. : .5);
    }
    double total = 0, moment = 0, band = 0;
    const double step = 1000./(sampleNs*spec.length);
    for (size_t k = 1; k < power.size(); ++k) {
        const double f = k*step;
        total += power[k];
        moment += power[k]*f;
        if (f >= 30 && f <= 34) band += power[k];
    }
    if (total == 0) return {};
    const auto peak = std::max_element(power.begin(),power.end())-power.begin();
    return {peak*step, moment/total, 100*(band/total)};
}

static bool isClipped(Samples wave)
{
    return std::any_of(wave.begin(),wave.end(),[](int v){ return std::abs(v) >= 32760; });
}

Reference::Reference(Samples reference, Settings parameters) : settings(parameters)
{
    if (reference.size() > 4096 || !settings.valid(int(reference.size()))) return;
    clipped = isClipped(reference);
    taps = coefficients(settings.cutoff);
    x = convolve(reference,taps);
    const auto *a = x.data()+settings.begin;
    const int width = settings.width;
    sum = std::accumulate(a,a+width,0.);
    energy = std::inner_product(a,a+width,a,0.) - sum*sum/width;
}

Result analyze(Samples reference, Samples signal, Settings settings)
{
    return Reference(reference,settings).match(signal);
}

Result Reference::match(Samples signal) const
{
    if (x.empty() || x.size() != signal.size()) return {Quality::Uncertain};
    if (clipped || isClipped(signal)) return {Quality::Clipped};
    const auto y = convolve(signal,taps);
    const auto [begin, width, radius, threshold, cutoff] = settings;
    const auto *a = x.data()+begin;
    constexpr double minVariance = 500.*500.;
    if (energy < width*minVariance) return {Quality::Weak};

    // 所有候选共享基准能量，仅跳过自身能量不足的窗口。-2 不在相关系数范围内。
    Series scores(2*radius+1, -2.);
    for (int lag = -radius; lag <= radius; ++lag) {
        const double *b = y.data() + (begin+lag);
        double s = 0, bb = 0, ab = 0;
        for (int i = 0; i < width; ++i) {
            s += b[i];
            bb += b[i]*b[i];
            ab += a[i]*b[i];
        }
        bb -= s*s/width;
        if (bb >= width*minVariance)
            scores[lag+radius] = std::clamp((ab - sum*s/width)/std::sqrt(energy*bb), -1., 1.);
    }
    const auto peak = std::max_element(scores.begin(), scores.end());
    const int k = int(peak - scores.begin());
    if (*peak == -2) return {Quality::Weak};
    if (k == 0 || k == 2*radius || *peak < threshold || scores[k-1] == -2 || scores[k+1] == -2)
        return {Quality::Uncertain, 0, *peak};
    for (int i = 0; i <= 2*radius; ++i)
        if (std::abs(i-k) > 3 && scores[i] > *peak - 0.04)
            return {Quality::Uncertain, 0, *peak};

    const double left = scores[k-1], right = scores[k+1];
    const double curvature = 2*(*peak) - left - right;
    if (curvature < 1e-8) return {Quality::Uncertain, 0, *peak};
    const double fraction = (right - left) / (2*curvature);
    return {Quality::Good, (k - radius + fraction)*sampleNs, *peak};
}

Reading evaluate(Samples reference, Samples group, Spec spec, Settings settings)
{
    return Reference(reference,settings).measure(group,spec);
}

Reading Reference::measure(Samples group, Spec spec, int threads) const
{
    if (!spec.valid() || x.size() != size_t(spec.length) ||
        group.size() != size_t(spec.length*spec.repeats)) return {{Quality::Uncertain}};
    // 在线长帧按帧分发，离线已按点并行，禁止二次分发。始终按帧号顺序做统计。
    std::array<Result,8> frames;
    auto one = [&](int j) { frames[j] = match(group.subspan(j*spec.length,spec.length)); };
    if (threads > 1 && spec.length == 4096 && spec.repeats > 1) {
        const std::atomic_bool cancel{false};
        if (!parallelFor(spec.repeats,threads,cancel,one))
            for (int j = 0; j < spec.repeats; ++j) one(j);
    } else {
        for (int j = 0; j < spec.repeats; ++j) one(j);
    }
    // Welford 在线更新方差，独立估时后再平均，避免波形强行对齐抹掉真实延迟。
    Reading out;
    double mean = 0, m2 = 0, corr = 0;
    for (int j = 0; j < spec.repeats; ++j) {
        const auto &r = frames[j];
        if (!r.valid()) { out.result = r; continue; }
        const double diff = r.delay-mean;
        mean += diff/++out.accepted;
        m2 += diff*(r.delay-mean);
        corr += r.correlation;
    }
    if (out.accepted*4 >= spec.repeats*3)
        out.result = {Quality::Good, mean, corr/out.accepted};
    if (out.accepted > 1) out.deviation = std::sqrt(std::max(0., m2/(out.accepted-1)));
    return out;
}
double interpolate(Grid g, std::span<const double> field, double x, double y, bool idw)
{
    // 输入为以步距为单位的网格坐标。缺少必要邻点时保持空洞，边缘不外推。
    constexpr double missing = std::numeric_limits<double>::quiet_NaN();
    if (g.step <= 0 || field.size() != size_t(g.size()) ||
        !(x >= 0 && y >= 0 && x <= g.cols()-1 && y <= g.rows()-1)) return missing;
    double value = 0, weight = 0;
    for (int row = int(y); row <= std::ceil(y); ++row) {
        for (int col = int(x); col <= std::ceil(x); ++col) {
            const double sample = field[row*g.cols()+col];
            if (!std::isfinite(sample)) return missing;
            const double dx = std::abs(x-col), dy = std::abs(y-row);
            if (dx == 0 && dy == 0) return sample;
            const double w = idw ? 1/(dx*dx+dy*dy) : (1-dx)*(1-dy);
            weight += w;
            value += w*sample;
        }
    }
    return value/weight;
}
} // namespace scan
