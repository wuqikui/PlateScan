#pragma once
#include "device.h"
#include <QThread>
#include <deque>
#include <optional>

namespace scan {
class ScanWorker;
struct Task {
    qint64 key = 0;
    QString name;
    Grid grid;
    std::optional<Wave> reference;
    std::vector<History> points;
    int measured = 0, good = 0;
    explicit Task(int step = 10) : grid{step}, points(grid.size()) {}
    void append(int id, const Reading &reading);
};

class Session final : public QObject {
    Q_OBJECT
public:
    enum State { Idle, Connecting, Scanning, Pausing };
    explicit Session(QObject *parent = nullptr);
    ~Session() override;
    QString open(const QString &path);
    QList<QPair<qint64, QString>> tasks() const;
    bool load(qint64 key);
    void reset(int step);
    void start(QString name, int singlePoint = -1);
    void pause();
    void breakLink();
    const Task &task() const { return current; }
    State state() const { return status; }
    bool connected() const { return device.connected(); }
signals:
    void frameQueued(int id); // 仅表示已投递，不能用作已保存计数
    void changed(int latestPoint = -1);
    void notice(QString text);
private:
    Device device;
    QThread processing;
    ScanWorker *worker;
    bool saving = false;
    QString deferredStop;
    void committed(int id, const Reading &reading, const QString &error);
    Task current;
    State status = Idle;
    std::deque<int> queue;
    void next();
    void accept(const Wave &wave);
    void stop(const QString &reason);
};
} // namespace scan
