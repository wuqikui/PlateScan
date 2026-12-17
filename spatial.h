#pragma once
#include "signalmodel.h"
#include <atomic>

namespace scan {
enum class Quantity { Delay, Stress, Quality, Dx, Dy, Magnitude, Peak, Centroid, Band };
struct Raster {
    int width = 0, height = 0;
    std::vector<float> values; // 行 0 对应板材底边，NaN 表示不可估计
};
struct Segment {
    double x1, y1, x2, y2; // 单位为测点间距
};
Series gradient(Grid g, const Series &stress, Quantity direction);
Raster reconstruct(Grid g, const Series &nodes, bool idw, int pixelsPerMm,
                   int threads, const std::atomic_bool &cancel);
std::vector<Segment> contours(Grid g, const Series &stress, double level);
}
