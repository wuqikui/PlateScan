#pragma once
#include <atomic>
#include <functional>

namespace scan {
// 同步分发独立工作单元。调用方也参与，返回时不再有任何任务访问传入的引用。
// 只从计算协调线程调用，内部单元保持串行，禁止嵌套等待同一个池。
bool parallelFor(int count, int threads, const std::atomic_bool &cancel,
                 const std::function<void(int)> &unit);
}
