#include "batch.h"
#include "spatial.h"
#include <bit>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>

using namespace scan;

// 只计浮点场重建。输出尺寸、逐像素摘要和耗时，方便核对并行结果。
static int spatialBench(int threads, bool idw)
{
    const Grid g{5};
    Series nodes(g.size());
    for (int i = 0; i < g.size(); ++i)
        nodes[i] = 90*std::sin(g.x(i)/65.)*std::cos(g.y(i)/45.);
    const std::atomic_bool cancel{false};
    for (int density : {2,4,8,16}) {
        const auto start = std::chrono::steady_clock::now();
        const auto r = reconstruct(g,nodes,idw,density,threads,cancel);
        const double ms = std::chrono::duration<double,std::milli>(
            std::chrono::steady_clock::now()-start).count();
        if (r.values.size() != size_t((300*density+1)*(200*density+1))) return 1;
        std::uint64_t hash = 14695981039346656037ull;
        for (float value : r.values) {
            if (!std::isfinite(value)) return 1;
            hash = (hash ^ std::bit_cast<std::uint32_t>(value))*1099511628211ull;
        }
        std::cout << (idw ? "IDW" : "linear") << ',' << threads << ',' << r.width << ','
                  << r.height << ',' << hash << ',' << ms << std::endl;
    }
    return 0;
}

// 用法：scan_bench B 4 [逐点结果文件]。数据生成、校验、写文件均在计时区外。
int main(int argc, char **argv)
{
    const std::string set = argc > 1 ? argv[1] : "B";
    const std::string workers = argc > 2 ? argv[2] : "1";
    if ((set != "A" && set != "B" && set != "C" && set != "D" && set != "linear" && set != "IDW") ||
        (workers != "1" && workers != "2" && workers != "4" && workers != "8")) return 2;
    const int threads = workers.front()-'0';
    if (set == "linear" || set == "IDW") return spatialBench(threads,set == "IDW");
    const bool full = set == "D";
    const Spec spec{set == "A" ? 512 : 4096, set == "C" || full ? 8 : 1, full};
    auto settings = Settings::defaults(spec.length);
    if (full) settings.cutoff = 16;
    const Grid g;
    const auto ref = pulse(0, 42, 12000, spec.length);
    std::vector<Wave> groups(g.size());
    std::uint64_t hash = 14695981039346656037ull;
    auto digest = [&](Samples data) {
        for (auto value : data) hash = (hash ^ std::uint16_t(value))*1099511628211ull;
    };
    digest(ref);
    for (int id = 0; id < g.size(); ++id) {
        for (int j = 0; j < spec.repeats; ++j) {
            const auto wave = simulate(g.x(id), g.y(id), 1, spec, j);
            groups[id].insert(groups[id].end(), wave.begin(), wave.end());
        }
        digest(groups[id]);
    }
    const std::atomic_bool cancel{false};
    const auto start = std::chrono::steady_clock::now();
    const auto result = computeBatch(Reference(ref,settings),groups,spec,threads,cancel,full);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now()-start).count();
    int valid = 0, frames = 0;
    double sum = 0;
    std::ofstream file;
    if (argc > 3) {
        file.open(argv[3]);
        if (!file) return 3;
        file << std::setprecision(17);
    }
    for (const auto &v : result) {
        valid += v.result.valid();
        frames += v.accepted;
        sum += v.result.delay + v.result.correlation + v.deviation;
        if (full) {
            if (!v.frequency.available()) return 1;
            sum += v.frequency.peak + v.frequency.centroid + v.frequency.band;
        }
        if (file.is_open()) {
            file << int(v.result.quality) << ',' << v.accepted << ','
            << v.result.delay << ',' << v.result.correlation << ',' << v.deviation;
            if (full) file << ',' << v.frequency.peak << ',' << v.frequency.centroid << ',' << v.frequency.band;
            file << '\n';
        }
    }
    std::cout << set << ',' << threads << ',' << hash << ',' << valid << ',' << frames
              << ',' << std::setprecision(15) << sum << ',' << ms << std::endl;
    return valid == 648 && frames == 648*spec.repeats && std::isfinite(sum) ? 0 : 1;
}
