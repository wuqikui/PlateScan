#include "spatial.h"
#include "parallel.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace scan {
Series gradient(Grid g, const Series &stress, Quantity direction)
{
    if (g.step <= 0 || g.step > 200 || stress.size() != size_t(g.size())) return {};
    Series out(g.size(),std::numeric_limits<double>::quiet_NaN());
    // 在实测网格按毫米差分，只有板边用单边差分，内部不跨过缺测点。
    for (int i = 0; i < g.size(); ++i) {
        if (!std::isfinite(stress[i])) continue;
        auto slope = [&](int pos, int count, int stride) {
            const int lo = pos == 0 ? i : i-stride;
            const int hi = pos+1 == count ? i : i+stride;
            return (stress[hi]-stress[lo])/((hi-lo)/stride*g.step);
        };
        const double dx = slope(i%g.cols(),g.cols(),1);
        const double dy = slope(i/g.cols(),g.rows(),g.cols());
        out[i] = direction == Quantity::Dx ? dx : direction == Quantity::Dy ? dy : std::hypot(dx,dy);
    }
    return out;
}

Raster reconstruct(Grid g, const Series &nodes, bool idw, int density,
                   int threads, const std::atomic_bool &cancel)
{
    if (cancel || (g.step != 5 && g.step != 10 && g.step != 20) ||
        nodes.size() != size_t(g.size()) ||
        (density != 2 && density != 4 && density != 8 && density != 16)) return {};
    Raster out{300*density+1,200*density+1,{}};
    out.values.resize(size_t(out.width)*out.height);
    const double spacing = density*g.step;
    // 每块独占连续行。直接从整数坐标求位置，防止累加误差把测点挪到空洞里。
    constexpr int rowsPerBlock = 16;
    const int blocks = (out.height + rowsPerBlock - 1) / rowsPerBlock;
    const bool ok = parallelFor(blocks, threads, cancel, [&](int block) {
        const int first = block * rowsPerBlock;
        const int end = std::min(out.height, first + rowsPerBlock);
        for (int y = first; y < end && !cancel; ++y) {
            auto *line = out.values.data()+y*out.width;
            for (int x = 0; x < out.width; ++x)
                line[x] = float(interpolate(g,nodes,x/spacing,y/spacing,idw));
        }
    });
    if (!ok) return {};
    return out;
}

std::vector<Segment> contours(Grid g, const Series &stress, double level)
{
    std::vector<Segment> lines;
    if (g.step <= 0 || stress.size() != size_t(g.size())) return lines;
    // Marching Squares 从左下角逆时针检查四条边。只处理四角都有效的网格。
    for (int y = 0; y+1 < g.rows(); ++y) {
        for (int x = 0; x+1 < g.cols(); ++x) {
            const int i = y*g.cols()+x;
            const double z[]{stress[i]-level,stress[i+1]-level,
                             stress[i+g.cols()+1]-level,stress[i+g.cols()]-level};
            if (!std::all_of(z,z+4,[](double v) { return std::isfinite(v); })) continue;
            constexpr int u[]{0,1,1,0}, v[]{0,0,1,1};
            double px[4], py[4];
            int n = 0;
            for (int a = 0; a < 4; ++a) {
                const int b = (a+1)%4;
                if ((z[a] >= 0) == (z[b] >= 0)) continue;
                const double t = z[a]/(z[a]-z[b]);
                px[n] = x+u[a]+t*(u[b]-u[a]);
                py[n++] = y+v[a]+t*(v[b]-v[a]);
            }
            auto join = [&](int a, int b) { lines.push_back({px[a],py[a],px[b],py[b]}); };
            if (n == 2) join(0,1);
            if (n == 4) {
                // 鞍点用双线性判别式决定连边，避免按遍历顺序随意连线。
                if (z[0]*z[2] >= z[1]*z[3]) { join(0,1); join(2,3); }
                else { join(0,3); join(1,2); }
            }
        }
    }
    return lines;
}
}
