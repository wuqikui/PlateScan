#pragma once
#include "device.h"
#include <QThread>
#include <deque>
#include <optional>
#include <atomic>

namespace scan {
class ScanWorker;
struct Comparison {
    int point, attempt;
    Reading original, revised;
};

struct Analysis {
    qint64 key = 0, task = 0;
    QString created;
    Settings settings;
    int threads = 1;
    bool hasSpectrum = true;
    std::vector<Comparison> rows;
};
using Entries = QList<QPair<qint64, QString>>;
struct Task {
    qint64 key = 0;
    QString name;
    Grid grid;
    Spec spec;
    bool legacy = false;
    std::optional<Wave> reference;
    std::vector<History> points;
    int measured = 0, good = 0;
    explicit Task(int step = 10, Spec config = {}) : grid{step}, spec(config), points(grid.size()) {}
    void append(int id, const Reading &reading);
};

class Session final : public QObject {
    Q_OBJECT
public:
    enum State { Idle, Connecting, Scanning, Pausing, Loading, Analyzing };
    explicit Session(QObject *parent = nullptr);
    ~Session() override;
    QString open(const QString &path);
    QList<QPair<qint64, QString>> tasks() const;
    bool load(qint64 key);
    void loadAsync(qint64 key);
    Wave frame(int id, int attempt, int repeat = 0) const;
    Entries versions() const;
    bool viewVersion(qint64 key);
    bool reanalyze(Settings settings, int threads);
    void cancel() { canceled.store(true); }
    const Analysis &analysis() const { return published; }
    void reset(int step, Spec config = {});
    void start(QString name, int singlePoint = -1);
    void pause();
    void breakLink();
    const Task &task() const { return current; }
    State state() const { return status; }
    bool connected() const { return device.connected(); }
signals:
    void loaded(bool ok);
    void progress(int completed);
    void analyzed(QString message);
    void frameQueued(int id); // 仅表示已投递，不能用作已保存计数
    void changed(int latestPoint = -1);
    void notice(QString text);
private:
    Device device;
    QThread processing;
    ScanWorker *worker;
    bool saving = false;
    QString deferredStop;
    void committed(int id, const Reading &reading, const Wave &first, const QString &error);
    void replace(Task task);
    Analysis published;
    std::atomic_bool canceled{false};
    Wave cached;
    int cachedId = -1, cachedAttempt = 0;
    Task current;
    State status = Idle;
    std::deque<int> queue;
    void next();
    void accept(const Wave &wave);
    void stop(const QString &reason);
};
} // namespace scan
