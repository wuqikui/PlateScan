#include "device.h"
#include <QCoreApplication>
#include <QTcpSocket>
#include <QtEndian>

namespace scan {
namespace {
// 固定长度大端帧。请求为 6 个 32 位字段，响应原样回显请求，附采样及校验。
constexpr quint32 magic = 0x50530101;
constexpr int headerSize = 24;
constexpr int frameSize = headerSize + 512*2 + 2;

QByteArray pack(quint32 serial, int id, int x, int y, int attempt)
{
    QByteArray bytes(headerSize, Qt::Uninitialized);
    int offset = 0;
    for (quint32 value : {magic, serial, quint32(id+1), quint32(x), quint32(y), quint32(attempt)}) {
        qToBigEndian(value, bytes.data() + offset);
        offset += 4;
    }
    return bytes;
}
} // namespace

int runSimulator(quint16 port)
{
    QTcpSocket link;
    link.setReadBufferSize(headerSize);
    QObject::connect(&link, &QTcpSocket::disconnected, qApp, &QCoreApplication::quit);
    QObject::connect(&link, &QTcpSocket::errorOccurred, qApp, &QCoreApplication::quit);
    QObject::connect(&link, &QTcpSocket::readyRead, &link, [&] {
        if (link.bytesAvailable() < headerSize) return;
        const auto header = link.read(headerSize);
        const auto field = [&](int index) { return qFromBigEndian<quint32>(header.data() + 4*index); };
        if (field(0) != magic || field(2) > 2501 || field(3) > 300 ||
            field(4) > 200 || field(5) > 1000) {
            link.abort();
            return;
        }
        const auto wave = field(2) == 0 ? pulse(0, 42) : simulate(field(3), field(4), field(5));
        QByteArray reply = header;
        reply.resize(frameSize);
        qToBigEndian<qint16>(wave.data(), wave.size(), reply.data() + headerSize);
        const auto crc = qChecksum(QByteArrayView(reply).first(frameSize-2));
        qToBigEndian(crc, reply.data() + frameSize-2);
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
        socket->setReadBufferSize(frameSize + 1);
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
    if (socket) {
        socket->disconnect(this);
        socket->abort();
        socket->deleteLater();
        socket = nullptr;
    }
    // 仅回收由本对象拉起的子进程。正常退出由 TCP 断开触发。
    if (child.state() != QProcess::NotRunning && !child.waitForFinished(300)) {
        child.kill();
        child.waitForFinished(500);
    }
}

void Device::fail(const QString &message)
{
    disconnectSimulator();
    emit failed(message);
}

void Device::request(int id, int x, int y, int attempt)
{
    if (!socket || !pending.isEmpty()) {
        fail("设备未就绪或上一请求尚未结束");
        return;
    }
    pending = pack(++serial, id, x, y, attempt);
    deadline.start();
    if (socket->write(pending) != pending.size()) fail("指令发送失败");
}

void Device::readFrame()
{
    if (socket->bytesAvailable() < frameSize) return;
    const auto data = socket->read(frameSize);
    if (pending.isEmpty() || !data.startsWith(pending) ||
        qChecksum(QByteArrayView(data).first(frameSize-2)) !=
        qFromBigEndian<quint16>(data.constData() + frameSize-2)) {
        fail("采集帧序号、坐标或校验不匹配");
        return;
    }
    Wave wave;
    qFromBigEndian<qint16>(data.constData()+headerSize, wave.size(), wave.data());
    pending.clear();
    deadline.stop();
    emit received(wave);
}
} // namespace scan
