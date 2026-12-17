#include "parallel.h"
#include <algorithm>
#include <array>
#include <vector>
#include <condition_variable>
#include <future>
#include <queue>
#include <thread>

namespace scan {
namespace {
// 最多七个辅助线程，按首次需要的并行度扩容。队列里放的是一组任务的执行器，
// 而不是每个像素或每帧一个对象。锁只保护队列，不覆盖实际计算。
class Pool {
    std::mutex mutex;
    std::condition_variable_any ready;
    std::queue<std::packaged_task<void()>> queue;
    std::vector<std::jthread> workers; // 最先析构，停止并等待线程后再释放队列

    void loop(std::stop_token stop) {
        while (true) {
            std::unique_lock lock(mutex);
            if (!ready.wait(lock, stop, [&] { return !queue.empty(); })) return;
            auto task = std::move(queue.front());
            queue.pop();
            lock.unlock();
            task();
        }
    }
public:
    std::future<void> submit(int capacity, std::packaged_task<void()> task) {
        auto done = task.get_future();
        {
            std::lock_guard lock(mutex);
            while (int(workers.size()) < capacity)
                workers.emplace_back([this](std::stop_token stop) { loop(stop); });
            queue.push(std::move(task));
        }
        ready.notify_one();
        return done;
    }
};
}

bool parallelFor(int count, int threads, const std::atomic_bool &cancel,
                 const std::function<void(int)> &unit)
{
    if (count <= 0 || cancel) return false;
    std::atomic_int next{0};
    std::atomic_bool failed{false};
    auto run = [&] {
        try {
            while (!failed && !cancel) {
                const int i = next.fetch_add(1);
                if (i >= count) break;
                unit(i);
            }
        } catch (...) {
            failed = true;
        }
    };
    const int helpers = std::min(count, std::clamp(threads,1,8))-1;
    std::array<std::future<void>,7> jobs;
    try {
        static Pool pool;
        for (int i = 0; i < helpers; ++i)
            jobs[i] = pool.submit(helpers, std::packaged_task<void()>(run));
        run();
    } catch (...) {
        failed = true;
    }
    // 即使某次提交失败，也必须等已经提交的任务结束，防止局部数据悬空。
    for (auto &job : jobs) if (job.valid()) job.wait();
    return !failed && !cancel;
}
}
