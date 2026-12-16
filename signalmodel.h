#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace scan {
// 固定采样规格也限定了单帧内存上限。所有时差以 ns 计，坐标以 mm 计。
using Wave = std::array<std::int16_t, 512>;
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
struct Reading {
    Wave wave{};
    Result result;
};
using History = std::vector<Reading>;

Result analyze(std::span<const std::int16_t, 512> reference,
               std::span<const std::int16_t, 512> signal);
Wave pulse(double delaySamples, unsigned seed, double amplitude = 12000);
Wave simulate(int x, int y, int attempt);
} // namespace scan
