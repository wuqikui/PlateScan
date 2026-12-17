#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace scan {
// Wave 可以是一帧或一次尝试的全部帧，按帧号连续排列。时间单位 ns。
using Wave = std::vector<std::int16_t>;
using Samples = std::span<const std::int16_t>;
struct Spec {
    int length = 512, repeats = 1;
    bool interference = false;
    bool valid() const {
        return (length == 512 || length == 4096) && (repeats == 1 || repeats == 4 || repeats == 8);
    }
};
struct Settings {
    int begin = 160, width = 176, radius = 14;
    double threshold = .90;
    double cutoff = 0; // MHz，0 表示关闭 FIR
    bool valid(int length) const;
    static Settings defaults(int length) {
        return length == 4096 ? Settings{1024, 2048, 128} : Settings{};
    }
};
constexpr double sampleNs = 10.0;
constexpr double demoFactor = 1.5; // 仅供教学的 MPa/ns 映射，不能用于实际材料

struct Grid {
    int step = 10;
    int cols() const { return 300 / step + 1; }
    int rows() const { return 200 / step + 1; }
    int size() const { return cols() * rows(); }
    int x(int id) const { return id % cols() * step; }
    int y(int id) const { return id / cols() * step; }
    // 点号始终按空间位置从左至右排列，只有采集顺序在奇数行反向。
    int pointAt(int order) const;
};

enum class Quality { Good, Weak, Clipped, Uncertain };
struct Result {
    Quality quality = Quality::Weak;
    double delay = 0;
    double correlation = 0;
    bool valid() const { return quality == Quality::Good; }
};
// 全部原始重复帧的平均功率谱特征。无频谱的旧版本和零能量输入均不显示数值。
struct Features {
    double peak = 0, centroid = 0, band = 0; // MHz、MHz、30–34 MHz 功率百分比
    bool available() const { return peak > 0; }
};
struct Reading {
    Result result;
    int accepted = 0;
    double deviation = 0; // 样本标准差，accepted < 2 时没有定义
    Features frequency{};
};
using History = std::vector<Reading>;
using Series = std::vector<double>;
// 在一组参数下只准备一次基准，多个线程可以共享同一个只读实例。
class Reference {
    Settings settings;
    Series x, taps;
    double sum = 0, energy = 0;
    bool clipped = false;
public:
    Reference(Samples reference, Settings parameters);
    Result match(Samples signal) const;
    Reading measure(Samples group, Spec spec, int threads = 1) const;
};
Features features(Samples group, Spec spec);
Series filter(Samples wave, double cutoff);
Series spectrum(std::span<const double> data);
double interpolate(Grid grid, std::span<const double> field, double x, double y, bool idw);
Result analyze(Samples reference, Samples signal, Settings settings = {});
Reading evaluate(Samples reference, Samples group, Spec spec, Settings settings);

Wave pulse(double delaySamples, unsigned seed, double amplitude = 12000, int length = 512);
Wave simulate(int x, int y, int attempt, Spec spec = {}, int repeat = 0);
} // namespace scan
