#include "scanworker.h"

namespace scan {
void Session::loadAsync(qint64 key)
{
    if (status != Idle) return;
    status = Loading;
    canceled = false;
    emit changed();
    // 工作线程只生成临时任务，校验全部通过才在主线程换入。析构屏障保证回调投递时
    // Session 仍然存在；Qt 会移除接收对象析构后尚未派发的事件。
    QMetaObject::invokeMethod(worker, [this, key] {
        Task data;
        const bool success = worker->load(key, data, canceled);
        QMetaObject::invokeMethod(this, [this, success, data = std::move(data)]() mutable {
            status = Idle;
            const bool ok = success && !canceled;
            if (ok) replace(std::move(data));
            else emit changed();
            emit loaded(ok);
        });
    });
}

Wave Session::frame(int id, int attempt, int repeat) const
{
    if (id < 0 || id >= current.grid.size() || attempt < 1 ||
        attempt > int(current.points[id].size()) || repeat < 0 || repeat >= current.spec.repeats)
        return {};
    // 实时显示使用提交回执中的首帧，其余历史波形按需读取，避免将全板波形留在界面。
    if (id == cachedId && attempt == cachedAttempt && !repeat) return cached;
    if (status != Idle) return {};
    Wave data;
    const Spec spec = current.spec;
    const qint64 key = current.key;
    QMetaObject::invokeMethod(worker, [&] { data = worker->group(key, id, attempt, spec); },
                              Qt::BlockingQueuedConnection);
    if (data.empty()) return {};
    auto first = data.begin() + spec.length*repeat;
    return {first, first + spec.length};
}

Entries Session::versions() const
{
    Entries list;
    if (status != Idle) return list;
    const auto key = current.key;
    QMetaObject::invokeMethod(worker, [&] { list = worker->versions(key); }, Qt::BlockingQueuedConnection);
    return list;
}

bool Session::viewVersion(qint64 key)
{
    if (status != Idle) return false;
    Analysis old;
    bool ok = false;
    QMetaObject::invokeMethod(worker, [&] { ok = worker->readVersion(key, current, old); },
                              Qt::BlockingQueuedConnection);
    if (ok) published = std::move(old);
    return ok;
}

bool Session::reanalyze(Settings settings, int threads)
{
    if (status != Idle || !current.reference || !current.measured ||
        !settings.valid(current.spec.length) || threads < 1 || threads > 8) return false;
    Analysis job;
    job.task = current.key;
    job.settings = settings;
    job.threads = threads;
    for (int id = 0; id < current.grid.size(); ++id) {
        const auto &h = current.points[id];
        if (!h.empty()) job.rows.push_back({id, int(h.size()), h.back(), {}});
    }
    status = Analyzing;
    canceled = false;
    emit changed();
    // 整个会话只允许一项离线作业，完成回调前不能再次启动。输入只包含摘要与基准。
    QMetaObject::invokeMethod(worker, [this, job = std::move(job), spec = current.spec,
                                       ref = *current.reference]() mutable {
        QString error;
        try {
            error = worker->run(job, spec, ref, canceled);
        } catch (const std::exception &) {
            error = "计算资源不足，未发布结果";
        }
        QMetaObject::invokeMethod(this, [this, job = std::move(job), error]() mutable {
            if (error.isEmpty()) published = std::move(job);
            status = Idle;
            emit changed();
            emit analyzed(error);
        });
    });
    return true;
}
} // namespace scan
