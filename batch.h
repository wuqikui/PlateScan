#pragma once
#include "signalmodel.h"
#include <atomic>

namespace scan {
// 同步批处理接口，调用结束前所有分发的任务结束，输入视图不会逃逸。
std::vector<Reading> computeBatch(const Reference &reference, std::span<const Wave> groups,
                                  Spec spec, int threads, const std::atomic_bool &cancel,
                                  bool withSpectrum);
std::vector<Reading> computeBatch(Samples reference, std::span<const Wave> groups,
                                  Spec spec, Settings settings, int threads,
                                  const std::atomic_bool &cancel);
}
