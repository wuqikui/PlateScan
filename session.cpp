#include "session.h"
#include "scanworker.h"
#include <utility>

namespace scan {
void Task::append(int id, const Reading &reading)
{
    // 补扫不覆盖原波形。统计采用最后一次检测，失败也必须如实反映。
    auto &history = points[id];
    if (history.empty()) ++measured;
    else if (history.back().result.valid()) --good;
    history.push_back(reading);
    if (history.back().result.valid()) ++good;
}

Session::Session(QObject *parent) : QObject(parent), worker(new ScanWorker)
{
    processing.setObjectName("WaveProcessing");
    worker->moveToThread(&processing);
    connect(&processing, &QThread::finished, worker, &QObject::deleteLater);
    connect(worker, &ScanWorker::finished, this, &Session::committed, Qt::QueuedConnection);
    connect(worker, &ScanWorker::progress, this, &Session::progress, Qt::QueuedConnection);
    processing.start();
    connect(&device, &Device::ready, this, &Session::next);
    connect(&device, &Device::received, this, &Session::accept);
    connect(&device, &Device::failed, this, [this](const QString &reason) {
        if (status == Loading || status == Analyzing) emit notice(reason);
        else stop(reason);
    });
}

Session::~Session()
{
    cancel();
    // 空操作排在最后一个采集任务之后。工作线程从不阻塞等待 GUI 回调。
    QMetaObject::invokeMethod(worker, [] {}, Qt::BlockingQueuedConnection);
    processing.quit();
    processing.wait();
}

// 非采集阶段保留同步接口，调用返回时局部变量仍有效。采集热路径使用异步投递。
QString Session::open(const QString &path)
{
    QString error;
    QMetaObject::invokeMethod(worker, [&] { error = worker->open(path); }, Qt::BlockingQueuedConnection);
    return error;
}

QList<QPair<qint64, QString>> Session::tasks() const
{
    QList<QPair<qint64, QString>> list;
    QMetaObject::invokeMethod(worker, [&] { list = worker->tasks(); }, Qt::BlockingQueuedConnection);
    return list;
}

bool Session::load(qint64 key)
{
    if (status != Idle) return false;
    Task loaded;
    bool ok = false;
    canceled = false;
    QMetaObject::invokeMethod(worker, [&] { ok = worker->load(key, loaded, canceled); }, Qt::BlockingQueuedConnection);
    if (!ok) return false;
    replace(std::move(loaded));
    return true;
}

void Session::replace(Task task)
{
    current = std::move(task);
    published = {};
    cachedId = -1;
    queue.clear();
    emit changed();
}

void Session::reset(int step, Spec config)
{
    if (status != Idle || !config.valid() || (step != 5 && step != 10 && step != 20)) return;
    replace(Task(step, config));
}

void Session::start(QString name, int singlePoint)
{
    if (status != Idle || singlePoint >= current.grid.size()) return;
    if (!current.key) {
        name = name.trimmed();
        if (name.isEmpty()) { emit notice("请填写工件编号"); return; }
        QString error;
        qint64 key = 0;
        const int step = current.grid.step;
        const Spec spec = current.spec;
        QMetaObject::invokeMethod(worker, [&] { error = worker->create(name, step, spec, key); },
                                  Qt::BlockingQueuedConnection);
        if (!error.isEmpty()) { emit notice(error); return; }
        current.key = key;
        current.name = name;
    }
    if (singlePoint >= 0) {
        queue = {singlePoint};
    } else if (queue.empty()) {
        // 首轮仅采集缺失点；首轮结束后再由操作员决定是否补扫异常点。
        const bool retry = current.measured == current.grid.size();
        for (int i = 0; i < current.grid.size(); ++i) {
            const int id = current.grid.pointAt(i);
            const auto &history = current.points[id];
            if (history.empty() || (retry && !history.back().result.valid())) queue.push_back(id);
        }
    }
    if (queue.empty()) { emit notice("全部测点均有效"); return; }
    status = Connecting;
    emit changed();
    if (device.connected()) next();
    else device.connectSimulator();
}

void Session::next()
{
    if (status == Pausing) { stop("已暂停，可继续采集"); return; }
    if (queue.empty()) { stop("本轮采集结束，数据已保存"); return; }
    status = Scanning;
    const int id = current.reference ? queue.front() : -1;
    const int attempt = id < 0 ? 1 : int(current.points[id].size())+1;
    if (attempt > 1000) { stop("已达到单点采集次数上限"); return; }
    if (id < 0) device.request(-1, 0, 0, 1, Spec{current.spec.length});
    else device.request(id, current.grid.x(id), current.grid.y(id), attempt, current.spec);
}

void Session::accept(const Wave &wave)
{
    if (queue.empty() || status == Idle) return;
    const int id = current.reference ? queue.front() : -1;
    const int attempt = id < 0 ? 1 : int(current.points[id].size())+1;
    saving = true;
    // 只有收到提交回执才请求下一帧，队列中至多一个任务。
    SampleJob job{current.key, id, attempt, current.spec, current.reference.value_or(wave), wave};
    QMetaObject::invokeMethod(worker, [target = worker, job] { target->process(job); },
                              Qt::QueuedConnection);
    emit frameQueued(id);
}

void Session::committed(int id, const Reading &reading, const Wave &first, const QString &error)
{
    Q_ASSERT(QThread::currentThread() == thread());
    saving = false;
    if (!error.isEmpty()) {
        deferredStop.clear();
        stop(error);
        return;
    }
    if (id < 0) current.reference = first;
    else {
        current.append(id, reading);
        cached = first;
        cachedId = id;
        cachedAttempt = int(current.points[id].size());
        queue.pop_front();
    }
    emit changed(id);
    if (!deferredStop.isEmpty()) stop(std::exchange(deferredStop, QString{}));
    else if (status != Idle) next();
}

void Session::pause()
{
    if (status == Scanning || status == Connecting) {
        status = Pausing;
        emit changed();
    }
}

void Session::breakLink()
{
    if (status == Loading || status == Analyzing) return;
    device.disconnectSimulator();
    stop("已断开模拟设备，重新开始将从未提交的测点继续");
}

void Session::stop(const QString &reason)
{
    // 已完整接收的帧可能正在提交，等待回执后才能切换任务或重新连接。
    if (saving) {
        deferredStop = reason;
        status = Pausing;
        emit changed();
        return;
    }
    status = Idle;
    emit changed();
    emit notice(reason);
}
} // namespace scan
