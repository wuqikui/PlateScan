#include "scanworker.h"
#include <QSqlQuery>
#include <QSqlError>
#include <QUuid>
#include <QtEndian>

namespace scan {
ScanWorker::~ScanWorker()
{
    // 连接在本线程创建，也必须在本线程释放。
    Q_ASSERT(QThread::currentThread() == thread());
    const auto connection = db.connectionName();
    db = {};
    if (!connection.isEmpty()) QSqlDatabase::removeDatabase(connection);
}

QString ScanWorker::open(const QString &path)
{
    db = QSqlDatabase::addDatabase("QSQLITE", QUuid::createUuid().toString());
    db.setDatabaseName(path);
    if (!db.open()) return db.lastError().text();
    QSqlQuery q(db);
    if (!q.exec("CREATE TABLE IF NOT EXISTS tasks(id INTEGER PRIMARY KEY, name TEXT NOT NULL,"
                "step INTEGER NOT NULL, created TEXT DEFAULT (datetime('now','localtime')))") ||
        !q.exec("CREATE TABLE IF NOT EXISTS samples(task INTEGER, point INTEGER, attempt INTEGER,"
                "wave BLOB NOT NULL, crc INTEGER, PRIMARY KEY(task,point,attempt))"))
        return q.lastError().text();
    return {};
}

QList<QPair<qint64, QString>> ScanWorker::tasks() const
{
    QList<QPair<qint64, QString>> list;
    QSqlQuery q("SELECT id,name,created FROM tasks ORDER BY id DESC", db);
    while (q.next())
        list.append({q.value(0).toLongLong(), q.value(2).toString() + "   " + q.value(1).toString()});
    return list;
}

bool ScanWorker::load(qint64 key, Task &out)
{
    QSqlQuery q(db);
    q.prepare("SELECT name,step FROM tasks WHERE id=?");
    q.addBindValue(key);
    if (!q.exec() || !q.next()) return false;
    const int step = q.value(1).toInt();
    if (step != 5 && step != 10 && step != 20) return false;
    Task loaded(step);
    loaded.key = key;
    loaded.name = q.value(0).toString();
    // -1 是本任务的基准波。整份记录校验通过后才替换正在浏览的任务。
    q.prepare("SELECT point,attempt,wave,crc FROM samples WHERE task=? ORDER BY point,attempt");
    q.addBindValue(key);
    if (!q.exec()) return false;
    while (q.next()) {
        const int id = q.value(0).toInt(), attempt = q.value(1).toInt();
        const auto data = q.value(2).toByteArray();
        if (id < -1 || id >= loaded.grid.size() || data.size() != 1024 ||
            qChecksum(data) != q.value(3).toUInt()) return false;
        Wave wave;
        qFromLittleEndian<qint16>(data.constData(), wave.size(), wave.data());
        if (id == -1) {
            if (attempt != 1 || !analyze(wave, wave).valid()) return false;
            loaded.reference = wave;
        } else {
            if (!loaded.reference || attempt != int(loaded.points[id].size())+1) return false;
            loaded.append(id, {wave, analyze(*loaded.reference, wave)});
        }
    }
    if (q.lastError().isValid()) return false;
    out = std::move(loaded);
    return true;
}

QString ScanWorker::create(const QString &name, int step, qint64 &key)
{
    QSqlQuery q(db);
    q.prepare("INSERT INTO tasks(name,step) VALUES(?,?)");
    q.addBindValue(name);
    q.addBindValue(step);
    if (!q.exec()) return q.lastError().text();
    key = q.lastInsertId().toLongLong();
    return {};
}

void ScanWorker::process(const SampleJob &job)
{
    Q_ASSERT(QThread::currentThread() == thread());
    const auto &[key, id, attempt, reference, wave] = job;
    const auto result = analyze(reference, wave);
    if (id < 0 && !result.valid()) {
        emit finished(id, {}, "基准信号异常，请重试");
        return;
    }

    // 无效测点也保留原始波形，便于与补扫结果对比。
    QByteArray data(1024, Qt::Uninitialized);
    qToLittleEndian<qint16>(wave.data(), wave.size(), data.data());
    QSqlQuery q(db);
    q.prepare("INSERT INTO samples VALUES(?,?,?,?,?)");
    q.addBindValue(key);
    q.addBindValue(id);
    q.addBindValue(attempt);
    q.addBindValue(data);
    q.addBindValue(int(qChecksum(data)));
    if (!q.exec()) {
        emit finished(id, {}, "保存失败：" + q.lastError().text());
        return;
    }
    emit finished(id, {wave, result}, {});
}
} // namespace scan
