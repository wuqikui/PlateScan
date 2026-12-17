#include "scanworker.h"
#include "batch.h"
#include <QDataStream>
#include <QDateTime>
#include <QElapsedTimer>
#include <QSqlError>
#include <QSqlQuery>
#include <algorithm>
#include <cmath>
#include <future>

namespace scan {
namespace {
// 分析记录的二进制格式版本，与 SQLite 表结构和 QDataStream 版本相互独立。
constexpr quint32 formatV11 = 0x01010001;
constexpr quint32 formatV12 = 0x01020001;
constexpr int pointsPerBatch = 128;
} // namespace

Entries ScanWorker::versions(qint64 task)
{
    QSqlQuery q(db);
    q.prepare("SELECT id,created FROM analyses WHERE task=? ORDER BY id DESC");
    q.addBindValue(task);
    Entries list;
    if (q.exec()) while (q.next()) list.append({q.value(0).toLongLong(), q.value(1).toString()});
    return list;
}

QString ScanWorker::run(Analysis &job, Spec spec, const Wave &ref, const std::atomic_bool &cancel)
{
    QElapsedTimer notify;
    notify.start();
    const int total = int(job.rows.size());
    const QString aborted = "已取消，保留上次分析";
    // 一批计算时只预读下一批。最多两批共 16 MiB 原始帧，SQLite 始终由本线程访问。
    const Reference reference(ref,job.settings);
    const int threads = job.threads;
    std::future<std::vector<Reading>> pending;
    int completed = 0;
    // 最后一轮没有新输入，仍需取回上一批结果后才能提交。
    for (int first = 0; ; first += pointsPerBatch) {
        const int end = std::min(first + pointsPerBatch, total);
        std::vector<Wave> inputs;
        for (int j = first; j < end; ++j) {
            if (cancel) return aborted;
            const auto &row = job.rows[j];
            inputs.push_back(group(job.task,row.point,row.attempt,spec));
            if (inputs.back().empty()) return "读取失败或波形校验错误";
        }
        if (pending.valid()) {
            const auto results = pending.get();
            if (cancel) return aborted;
            const int expected = std::min(first, total) - completed;
            if (results.size() != size_t(expected)) return "计算未完成";
            for (const auto &reading : results) job.rows[completed++].revised = reading;
            if (notify.elapsed() >= 100) { emit progress(completed); notify.restart(); }
        }
        if (first >= total) break;
        // 按值移交波形。提前返回时 async 的 future 先等待结束，再销毁基准和取消标记。
        pending = std::async(std::launch::async,
            [batch = std::move(inputs), &reference, spec, threads, &cancel] {
                return computeBatch(reference,batch,spec,threads,cancel,true);
            });
    }

    // 保存算法版本、输入尝试号与计算结果。原始测量不可变，无需再复制每条波形。
    QByteArray data;
    QDataStream out(&data, QIODevice::WriteOnly);
    out.setVersion(QDataStream::Qt_6_5);
    const auto &s = job.settings;
    out << formatV12 << s.begin << s.width << s.radius << s.threshold << s.cutoff
        << job.threads << total;
    for (const auto &row : job.rows) {
        const auto &v = row.revised;
        out << row.point << row.attempt << int(v.result.quality) << v.result.delay
            << v.result.correlation << v.accepted << v.deviation
            << v.frequency.peak << v.frequency.centroid << v.frequency.band;
    }
    if (out.status() != QDataStream::Ok) return "分析结果编码失败";
    QSqlQuery q(db);
    job.created = QDateTime::currentDateTime().toString("yyyy-MM-dd hh:mm:ss");
    q.prepare("INSERT INTO analyses(task,created,data,crc) VALUES(?,?,?,?)");
    q.addBindValue(job.task);
    q.addBindValue(job.created);
    q.addBindValue(data);
    q.addBindValue(int(qChecksum(data)));
    // 进入最后一次原子提交后，成功返回的版本始终发布。
    if (cancel) return aborted;
    if (!q.exec()) return "分析未保存：" + q.lastError().text();
    job.key = q.lastInsertId().toLongLong();
    return {};
}

bool ScanWorker::readVersion(qint64 key, const Task &task, Analysis &out)
{
    QSqlQuery q(db);
    q.prepare("SELECT created,data,crc FROM analyses WHERE id=? AND task=?");
    q.addBindValue(key);
    q.addBindValue(task.key);
    if (!q.exec() || !q.next()) return false;
    const auto data = q.value(1).toByteArray();
    if (qChecksum(data) != q.value(2).toUInt()) return false;
    out.key = key;
    out.task = task.key;
    out.created = q.value(0).toString();
    QDataStream in(data);
    in.setVersion(QDataStream::Qt_6_5);
    quint32 version = 0;
    int total = 0;
    auto &s = out.settings;
    in >> version >> s.begin >> s.width >> s.radius >> s.threshold >> s.cutoff >> out.threads >> total;
    if (version != formatV11 && version != formatV12) return false;
    out.hasSpectrum = version == formatV12;
    if (!s.valid(task.spec.length) || total < 1 ||
        total > task.measured || out.threads < 1 || out.threads > 8) return false;
    int previous = -1;
    for (int i = 0; i < total; ++i) {
        Comparison row{};
        auto &v = row.revised;
        int quality = -1;
        in >> row.point >> row.attempt >> quality >> v.result.delay >> v.result.correlation
           >> v.accepted >> v.deviation;
        if (out.hasSpectrum) {
            auto &f = v.frequency;
            in >> f.peak >> f.centroid >> f.band;
            if (!(f.peak >= 0 && f.peak <= 50 && f.centroid >= 0 && f.centroid <= 50 &&
                  f.band >= 0 && f.band <= 100)) return false;
        }
        if (!std::isfinite(v.result.delay) || !std::isfinite(v.result.correlation) ||
            !std::isfinite(v.deviation) || v.deviation < 0) return false;
        if (in.status() != QDataStream::Ok || row.point <= previous || row.point >= task.grid.size()
            || row.attempt < 1 || row.attempt > int(task.points[row.point].size())
            || quality < 0 || quality > 3 || v.accepted < 0 || v.accepted > task.spec.repeats)
            return false;
        previous = row.point;
        v.result.quality = Quality(quality);
        row.original = task.points[row.point][row.attempt-1];
        out.rows.push_back(row);
    }
    return in.atEnd();
}
} // namespace scan
