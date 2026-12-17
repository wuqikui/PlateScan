#include "device.h"
#include <QCoreApplication>
#include <QTcpSocket>
#include <QtEndian>

namespace scan {
namespace {
constexpr quint32 magic = 0x50530201;
constexpr int headerSize = 40;
quint32 field(QByteArrayView bytes, int index)
{
    return qFromBigEndian<quint32>(bytes.data() + 4*index);
}
} // namespace

QByteArray requestHeader(quint32 serial, int id, int x, int y, int attempt, Spec spec, int repeat)
{
    QByteArray bytes(headerSize, Qt::Uninitialized);
    int offset = 0;
    for (quint32 value : {magic, serial, quint32(id+1), quint32(x), quint32(y), quint32(attempt),
                          quint32(spec.length), quint32(spec.repeats), quint32(spec.interference),
                          quint32(repeat)}) {
        qToBigEndian(value, bytes.data() + offset);
        offset += 4;
    }
    return bytes;
}

bool decodeFrame(QByteArrayView bytes, QByteArrayView expected, Wave &out)
{
    if (expected.size() != headerSize || !bytes.startsWith(expected)) return false;
    const auto n = field(expected, 6);
    if ((n != 512 && n != 4096) || bytes.size() != headerSize + n*2 + 2 ||
        qChecksum(bytes.first(bytes.size()-2)) != qFromBigEndian<quint16>(bytes.data()+bytes.size()-2))
        return false;
    out.resize(n);
    qFromBigEndian<qint16>(bytes.data()+headerSize, n, out.data());
    return true;
}

int runSimulator(quint16 port)
{
    QTcpSocket link;
    link.setReadBufferSize(headerSize);
    QObject::connect(&link, &QTcpSocket::disconnected, qApp, &QCoreApplication::quit);
    QObject::connect(&link, &QTcpSocket::errorOccurred, qApp, &QCoreApplication::quit);
    QObject::connect(&link, &QTcpSocket::readyRead, &link, [&] {
        if (link.bytesAvailable() < headerSize) return;
        const auto header = link.read(headerSize);
        const Spec spec{int(field(header, 6)), int(field(header, 7)), field(header, 8) != 0};
        if (field(header, 0) != magic || field(header, 2) > 2501 || field(header, 3) > 300 ||
            field(header, 4) > 200 || field(header, 5) > 1000 || !spec.valid() ||
            field(header, 9) != 0) {
            link.abort();
            return;
        }
        // 一次定位触发一组采集。每帧带独立帧号和 CRC，无须为每帧再等一次 TCP 往返。
        const int frameSize = headerSize + spec.length*2 + 2;
        QByteArray reply;
        reply.reserve(frameSize * spec.repeats);
        for (int i = 0; i < spec.repeats; ++i) {
            const auto wave = field(header, 2) == 0 ? pulse(0, 42, 12000, spec.length) :
                simulate(field(header, 3), field(header, 4), field(header, 5), spec, i);
            QByteArray frame = header;
            frame.resize(frameSize);
            qToBigEndian(quint32(i), frame.data()+36);
            qToBigEndian<qint16>(wave.data(), wave.size(), frame.data() + headerSize);
            const auto crc = qChecksum(QByteArrayView(frame).first(frameSize-2));
            qToBigEndian(crc, frame.data() + frameSize-2);
            reply.append(frame);
        }
        // 模拟定位和采集耗时；事件循环在等待期间仍可响应断开。
        QTimer::singleShot(24, &link, [&link, reply] { link.write(reply); });
    });
    QTimer::singleShot(0, &link, [&] { link.connectToHost(QHostAddress::LocalHost, port); });
    return QCoreApplication::exec();
}

Device::Device(QObject *parent) : QObject(parent)
{
    deadline.setSingleShot(true);
    deadline.setInterval(5000);
    connect(&deadline, &QTimer::timeout, this, [this] { fail("模拟设备响应超时"); });
    connect(&child, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
        if (listener.isListening() || socket) fail("模拟设备进程异常：" + child.errorString());
    });
    connect(&listener, &QTcpServer::newConnection, this, [this] {
        socket = listener.nextPendingConnection();
        listener.close();
        deadline.stop();
        socket->setReadBufferSize(8*(headerSize + 4096*2 + 2));
        connect(socket, &QTcpSocket::readyRead, this, &Device::readFrame);
        connect(socket, &QTcpSocket::disconnected, this, [this] { fail("设备连接中断"); });
        emit ready();
    });
}

Device::~Device()
{
    disconnectSimulator();
}

void Device::connectSimulator()
{
    if (socket || listener.isListening()) return;
    if (!listener.listen(QHostAddress::LocalHost, 0)) {
        emit failed(listener.errorString());
        return;
    }
    deadline.start();
    child.start(QCoreApplication::applicationFilePath(),
                {"--device", QString::number(listener.serverPort())});
}

void Device::disconnectSimulator()
{
    deadline.stop();
    listener.close();
    pending.clear();
    group.clear();
    if (socket) {
        socket->disconnect(this);
        socket->abort();
        socket->deleteLater();
        socket = nullptr;
    }
    // 仅回收由本对象拉起的子进程。正常退出由 TCP 断开触发。
    if (child.state() == QProcess::NotRunning) return;
    child.waitForFinished(1000);
    if (child.state() != QProcess::NotRunning) {
        child.kill();
        child.waitForFinished(3000);
    }
}

void Device::fail(const QString &message)
{
    disconnectSimulator();
    emit failed(message);
}

void Device::request(int id, int x, int y, int attempt, Spec config)
{
    if (!config.valid() || !socket || !pending.isEmpty()) {
        fail("设备未就绪或上一请求尚未结束");
        return;
    }
    spec = config;
    group.clear();
    group.reserve(spec.length * spec.repeats);
    repeat = 0;
    pending = requestHeader(++serial, id, x, y, attempt, spec, repeat);
    deadline.start();
    if (socket->write(pending) != pending.size()) fail("指令发送失败");
}

void Device::readFrame()
{
    if (pending.isEmpty()) { fail("收到非预期采集帧"); return; }
    const int frameSize = headerSize + spec.length*2 + 2;
    Wave wave;
    while (repeat < spec.repeats) {
        if (socket->bytesAvailable() < headerSize) return;
        qToBigEndian(quint32(repeat), pending.data()+36);
        if (socket->peek(headerSize) != pending) { fail("采集帧身份或采样规格不匹配"); return; }
        if (socket->bytesAvailable() < frameSize) return;
        if (!decodeFrame(socket->read(frameSize), pending, wave)) {
            fail("采集帧长度或校验错误");
            return;
        }
        group.insert(group.end(), wave.begin(), wave.end());
        ++repeat;
    }
    if (socket->bytesAvailable()) { fail("收到多余采集数据"); return; }
    pending.clear();
    deadline.stop();
    emit received(group);
}
} // namespace scan
