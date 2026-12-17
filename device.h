#pragma once
#include "signalmodel.h"
#include <QObject>
#include <QProcess>
#include <QTcpServer>
#include <QTimer>

namespace scan {
// 请求和响应共用定长头，重复帧号从零开始，响应长度由已发请求决定。
QByteArray requestHeader(quint32 serial, int id, int x, int y, int attempt, Spec spec, int repeat);
bool decodeFrame(QByteArrayView bytes, QByteArrayView expected, Wave &out);
// 上位机只允许一条在途指令。暂停时等本次采集提交，断线时直接丢弃半帧。
class Device final : public QObject {
    Q_OBJECT
public:
    explicit Device(QObject *parent = nullptr);
    ~Device() override;
    void connectSimulator();
    void disconnectSimulator();
    void request(int id, int x, int y, int attempt, Spec spec);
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
    Wave group;
    Spec spec;
    int repeat = 0;
    quint32 serial = 0;
    void fail(const QString &message);
    void readFrame();
};

// 同一个可执行文件的 --device 模式，独立进程，不创建窗口。
int runSimulator(quint16 port);
} // namespace scan
