#pragma once
#include "session.h"
#include <QSqlDatabase>

namespace scan {
// 每次跨线程传递完整快照，不让工作线程访问界面持有的 Task。
struct SampleJob {
    qint64 key;
    int id, attempt;
    Spec spec;
    Wave reference, wave;
};

class ScanWorker final : public QObject {
    Q_OBJECT
public:
    ~ScanWorker() override;
    QString open(const QString &path);
    QList<QPair<qint64, QString>> tasks() const;
    bool load(qint64 key, Task &out, const std::atomic_bool &cancel);
    Wave group(qint64 key, int id, int attempt, Spec spec);
    Entries versions(qint64 task);
    bool readVersion(qint64 key, const Task &task, Analysis &out);
    QString run(Analysis &job, Spec spec, const Wave &ref, const std::atomic_bool &cancel);
    QString create(const QString &name, int step, Spec spec, qint64 &key);
    void process(const SampleJob &job);
signals:
    void progress(int completed);
    void finished(int id, scan::Reading reading, scan::Wave first, QString error);
private:
    QSqlDatabase db;
};
} // namespace scan
