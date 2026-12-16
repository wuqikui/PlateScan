#pragma once
#include "signalmodel.h"
#include <QObject>
#include <QProcess>
#include <QTcpServer>
#include <QTimer>

namespace scan {
// 上位机只允许一条在途指令。暂停时等本次采集提交，断线时直接丢弃半帧。
class Device final : public QObject {
    Q_OBJECT
public:
    explicit Device(QObject *parent = nullptr);
    ~Device() override;
    void connectSimulator();
    void disconnectSimulator();
    void request(int id, int x, int y, int attempt);
    bool connected() const { return socket != nullptr; }
signals:
    void ready();
    void received(const scan::Wave &wave);
    void failed(QString reason);
private:
    QTcpServer listener;
    QProcess child;
    QTcpSocket *socket = nullptr;
    QTimer deadline;
    QByteArray pending;
    quint32 serial = 0;
    void fail(const QString &message);
    void readFrame();
};

// 同一个可执行文件的 --device 模式，独立进程，不创建窗口。
int runSimulator(quint16 port);
} // namespace scan
