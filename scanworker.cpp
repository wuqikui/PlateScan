#include "scanworker.h"
#include <QSqlQuery>
#include <QSqlError>
#include <QUuid>
#include <QtEndian>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <cmath>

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
    // 首次使用 1.1 时做一致性快照，旧库不写入。即使迁移中断也不会损坏旧文件。
    const QFileInfo dest(path);
    const QString old = dest.dir().filePath("scans-v1.sqlite");
    if (dest.fileName() == "scans-v2.sqlite" && !dest.exists() && QFile::exists(old)) {
        db.setDatabaseName(old);
        db.setConnectOptions("QSQLITE_OPEN_READONLY");
        if (!db.open()) return db.lastError().text();
        {
            QSqlQuery backup(db);
            backup.prepare("VACUUM INTO ?");
            backup.addBindValue(path);
            if (!backup.exec()) return backup.lastError().text();
        }
        db.close();
        db.setConnectOptions({});
    }
    db.setDatabaseName(path);
    if (!db.open()) return db.lastError().text();
    QSqlQuery q(db);
    if (!q.exec("CREATE TABLE IF NOT EXISTS tasks(id INTEGER PRIMARY KEY, name TEXT NOT NULL,"
                "step INTEGER NOT NULL, created TEXT DEFAULT (datetime('now','localtime')))") ||
        !q.exec("CREATE TABLE IF NOT EXISTS samples(task INTEGER, point INTEGER, attempt INTEGER,"
                "wave BLOB NOT NULL, crc INTEGER, PRIMARY KEY(task,point,attempt))"))
        return q.lastError().text();
    if (!q.exec("PRAGMA user_version") || !q.next()) return "无法确认数据库版本";
    const int version = q.value(0).toInt();
    q.finish();
    if (version == 2) return {};
    if (version != 0 || !db.transaction()) return "不支持的数据库版本或写入失败";
    // 样本组用一个小端 BLOB 顺序存放。由组内偏移确定重复帧号，单次 INSERT 原子提交。
    for (const auto statement : {
        "ALTER TABLE tasks ADD COLUMN length INTEGER NOT NULL DEFAULT 512",
        "ALTER TABLE tasks ADD COLUMN repeats INTEGER NOT NULL DEFAULT 1",
        "ALTER TABLE tasks ADD COLUMN noise INTEGER NOT NULL DEFAULT 0",
        "ALTER TABLE samples ADD COLUMN quality INTEGER",
        "ALTER TABLE samples ADD COLUMN delay REAL",
        "ALTER TABLE samples ADD COLUMN corr REAL",
        "ALTER TABLE samples ADD COLUMN accepted INTEGER",
        "ALTER TABLE samples ADD COLUMN deviation REAL",
        "CREATE TABLE analyses(id INTEGER PRIMARY KEY, task INTEGER, created TEXT, data BLOB, crc INTEGER)",
        "PRAGMA user_version=2"}) {
        if (!q.exec(statement)) {
            db.rollback();
            return "升级失败：" + q.lastError().text();
        }
    }
    if (!db.commit()) { db.rollback(); return "数据库升级未提交"; }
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

namespace {
Wave decode(const QSqlQuery &q, int column, int count)
{
    const auto bytes = q.value(column).toByteArray();
    if (bytes.size() != 2*count || q.value(column+1).isNull() ||
        qChecksum(bytes) != q.value(column+1).toUInt()) return {};
    Wave data(count);
    qFromLittleEndian<qint16>(bytes.constData(), data.size(), data.data());
    return data;
}
}

Wave ScanWorker::group(qint64 key, int id, int attempt, Spec spec)
{
    if (!spec.valid()) return {};
    QSqlQuery q(db);
    q.prepare("SELECT wave,crc FROM samples WHERE task=? AND point=? AND attempt=?");
    q.addBindValue(key);
    q.addBindValue(id);
    q.addBindValue(attempt);
    if (!q.exec() || !q.next()) return {};
    return decode(q, 0, spec.length*spec.repeats);
}

bool ScanWorker::load(qint64 key, Task &out, const std::atomic_bool &cancel)
{
    QSqlQuery q(db);
    q.prepare("SELECT name,step,length,repeats,noise FROM tasks WHERE id=?");
    q.addBindValue(key);
    if (!q.exec() || !q.next()) return false;
    const int step = q.value(1).toInt();
    if (step != 5 && step != 10 && step != 20) return false;
    const Spec spec{q.value(2).toInt(), q.value(3).toInt(), q.value(4).toBool()};
    if (!spec.valid()) return false;
    Task loaded(step, spec);
    loaded.key = key;
    loaded.name = q.value(0).toString();
    // -1 是本任务的基准波。整份记录校验通过后才替换正在浏览的任务。
    q.prepare("SELECT point,attempt,wave,crc,quality,delay,corr,accepted,deviation FROM samples WHERE task=? ORDER BY point,attempt");
    q.addBindValue(key);
    if (!q.exec()) return false;
    while (q.next()) {
        const int id = q.value(0).toInt(), attempt = q.value(1).toInt();
        if (cancel || id < -1 || id >= loaded.grid.size() || attempt < 1 || attempt > 1000) return false;
        auto wave = decode(q, 2, spec.length * (id == -1 ? 1 : spec.repeats));
        if (wave.empty()) return false;
        const auto settings = Settings::defaults(spec.length);
        if (id == -1) {
            if (attempt != 1 || !analyze(wave, wave, settings).valid()) return false;
            loaded.reference = std::move(wave);
        } else {
            if (!loaded.reference || attempt != int(loaded.points[id].size())+1) return false;
            if (q.value(4).isNull()) {
                // 1.0 没有保存结果，按旧版参数从原始帧重建。
                loaded.legacy = true;
                loaded.append(id, evaluate(*loaded.reference, wave, spec, settings));
            } else {
                const int quality = q.value(4).toInt();
                const int count = q.value(7).toInt();
                if (quality < 0 || quality > 3 || count < 0 || count > spec.repeats ||
                    (quality == 0) != (count*4 >= spec.repeats*3)) return false;
                Reading r{{Quality(quality), q.value(5).toDouble(), q.value(6).toDouble()},
                          count, q.value(8).toDouble()};
                if (!(std::abs(r.result.delay) <= 2560) || !(std::abs(r.result.correlation) <= 1) ||
                    !std::isfinite(r.deviation) || r.deviation < 0) return false;
                loaded.append(id, r);
            }
        }
    }
    if (q.lastError().isValid()) return false;
    out = std::move(loaded);
    return true;
}

QString ScanWorker::create(const QString &name, int step, Spec spec, qint64 &key)
{
    QSqlQuery q(db);
    q.prepare("INSERT INTO tasks(name,step,length,repeats,noise) VALUES(?,?,?,?,?)");
    q.addBindValue(name);
    q.addBindValue(step);
    q.addBindValue(spec.length);
    q.addBindValue(spec.repeats);
    q.addBindValue(int(spec.interference));
    if (!q.exec()) return q.lastError().text();
    key = q.lastInsertId().toLongLong();
    return {};
}

void ScanWorker::process(const SampleJob &job)
{
    Q_ASSERT(QThread::currentThread() == thread());
    const auto &[key, id, attempt, spec, reference, wave] = job;
    const int count = id < 0 ? 1 : spec.repeats;
    if (!spec.valid() || int(wave.size()) != spec.length*count) {
        emit finished(id, {}, {}, "采样长度不符");
        return;
    }
    Reading reading;
    try {
        reading = Reference(reference, Settings::defaults(spec.length)).measure(wave,{spec.length,count},4);
    } catch (const std::exception &) {
        emit finished(id, {}, {}, "计算资源不足，请重试");
        return;
    }
    if (id < 0 && !reading.result.valid()) {
        emit finished(id, {}, {}, "基准信号异常，请重试");
        return;
    }
    QByteArray data(wave.size()*2, Qt::Uninitialized);
    qToLittleEndian<qint16>(wave.data(), wave.size(), data.data());
    QSqlQuery q(db);
    q.prepare("INSERT INTO samples(task,point,attempt,wave,crc,quality,delay,corr,accepted,deviation)"
              " VALUES(?,?,?,?,?,?,?,?,?,?)");
    q.addBindValue(key);
    q.addBindValue(id);
    q.addBindValue(attempt);
    q.addBindValue(data);
    q.addBindValue(int(qChecksum(data)));
    q.addBindValue(int(reading.result.quality));
    q.addBindValue(reading.result.delay);
    q.addBindValue(reading.result.correlation);
    q.addBindValue(reading.accepted);
    q.addBindValue(reading.deviation);
    if (!q.exec()) {
        emit finished(id, {}, {}, "保存失败：" + q.lastError().text());
        return;
    }
    emit finished(id, reading, Wave(wave.begin(), wave.begin()+spec.length), {});
}
} // namespace scan
