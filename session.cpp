#include "session.h"
#include <QSqlQuery>
#include <QSqlError>
#include <QUuid>
#include <QtEndian>

namespace scan {
void Task::append(int id, const Wave &wave)
{
    // 补扫不覆盖原波形。统计采用最后一次检测，失败也必须如实反映。
    auto &history = points[id];
    if (history.empty()) ++measured;
    else if (history.back().result.valid()) --good;
    history.push_back({wave, analyze(*reference, wave)});
    if (history.back().result.valid()) ++good;
}

Session::Session(QObject *parent) : QObject(parent)
{
    connect(&device, &Device::ready, this, &Session::next);
    connect(&device, &Device::received, this, &Session::accept);
    connect(&device, &Device::failed, this, &Session::stop);
}

Session::~Session()
{
    const auto connection = db.connectionName();
    db = {};
    if (!connection.isEmpty()) QSqlDatabase::removeDatabase(connection);
}

QString Session::open(const QString &path)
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

QList<QPair<qint64, QString>> Session::tasks() const
{
    QList<QPair<qint64, QString>> list;
    QSqlQuery q("SELECT id,name,created FROM tasks ORDER BY id DESC", db);
    while (q.next())
        list.append({q.value(0).toLongLong(), q.value(2).toString() + "   " + q.value(1).toString()});
    return list;
}

bool Session::load(qint64 key)
{
    if (status != Idle) return false;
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
            loaded.append(id, wave);
        }
    }
    if (q.lastError().isValid()) return false;
    current = std::move(loaded);
    queue.clear();
    emit changed();
    return true;
}

void Session::reset(int step)
{
    if (status != Idle || (step != 5 && step != 10 && step != 20)) return;
    current = Task(step);
    queue.clear();
    emit changed();
}

void Session::start(QString name, int singlePoint)
{
    if (status != Idle || singlePoint >= current.grid.size()) return;
    if (!current.key) {
        name = name.trimmed();
        if (name.isEmpty()) { emit notice("请填写工件编号"); return; }
        QSqlQuery q(db);
        q.prepare("INSERT INTO tasks(name,step) VALUES(?,?)");
        q.addBindValue(name);
        q.addBindValue(current.grid.step);
        if (!q.exec()) { emit notice(q.lastError().text()); return; }
        current.key = q.lastInsertId().toLongLong();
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
    if (id < 0) device.request(-1, 0, 0, 1);
    else device.request(id, current.grid.x(id), current.grid.y(id), attempt);
}

void Session::accept(const Wave &wave)
{
    if (queue.empty() || status == Idle) return;
    const int id = current.reference ? queue.front() : -1;
    if (id < 0 && !analyze(wave, wave).valid()) { stop("基准信号异常，请重试"); return; }

    // 一条 INSERT 就是一笔 SQLite 事务。提交失败时不推进队列，避免丢点。
    QByteArray data(1024, Qt::Uninitialized);
    qToLittleEndian<qint16>(wave.data(), wave.size(), data.data());
    QSqlQuery q(db);
    q.prepare("INSERT INTO samples VALUES(?,?,?,?,?)");
    q.addBindValue(current.key);
    q.addBindValue(id);
    q.addBindValue(id < 0 ? 1 : int(current.points[id].size())+1);
    q.addBindValue(data);
    q.addBindValue(int(qChecksum(data)));
    if (!q.exec()) { stop("保存失败：" + q.lastError().text()); return; }
    if (id < 0) current.reference = wave;
    else {
        current.append(id, wave);
        queue.pop_front();
    }
    emit changed(id);
    if (status != Idle) next();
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
    device.disconnectSimulator();
    stop("已断开模拟设备，重新开始将从未提交的测点继续");
}

void Session::stop(const QString &reason)
{
    status = Idle;
    emit changed();
    emit notice(reason);
}
} // namespace scan
