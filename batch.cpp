#include "batch.h"
#include "parallel.h"

namespace scan {
std::vector<Reading> computeBatch(const Reference &reference, std::span<const Wave> groups,
                                  Spec spec, int threads, const std::atomic_bool &cancel,
                                  bool withSpectrum)
{
    if (groups.empty() || cancel) return {};
    std::vector<Reading> output(groups.size());
    // 分析和频谱共享同一组输入。每个点只写自己的槽，不改变容器容量。
    const bool ok = parallelFor(int(groups.size()), threads, cancel, [&](int i) {
        output[i] = reference.measure(groups[i],spec);
        if (withSpectrum && !cancel) output[i].frequency = features(groups[i],spec);
    });
    if (!ok) return {};
    return output;
}

std::vector<Reading> computeBatch(Samples reference, std::span<const Wave> groups,
                                  Spec spec, Settings settings, int threads,
                                  const std::atomic_bool &cancel)
{
    return computeBatch(Reference(reference,settings),groups,spec,threads,cancel,false);
}
}
