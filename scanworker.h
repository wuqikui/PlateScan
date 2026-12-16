#pragma once
#include "session.h"
#include <QSqlDatabase>

namespace scan {
// 每次跨线程传递完整快照，不让工作线程访问界面持有的 Task。
struct SampleJob {
    qint64 key;
    int id, attempt;
    Wave reference, wave;
};

class ScanWorker final : public QObject {
    Q_OBJECT
public:
    ~ScanWorker() override;
    QString open(const QString &path);
    QList<QPair<qint64, QString>> tasks() const;
    bool load(qint64 key, Task &out);
    QString create(const QString &name, int step, qint64 &key);
    void process(const SampleJob &job);
signals:
    void finished(int id, scan::Reading reading, QString error);
private:
    QSqlDatabase db;
};
} // namespace scan
