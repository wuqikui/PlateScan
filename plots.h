#pragma once
#include "session.h"
#include <QWidget>
#include "spatial.h"
#include <QThreadPool>
#include <memory>

class PlateMap : public QWidget {
    Q_OBJECT
public:
    explicit PlateMap(const scan::Task &task);
    int selected = -1;
    ~PlateMap() override;
    scan::Quantity mode = scan::Quantity::Delay;
    int density = 2, threads = 4;
    bool isolines = false;
    QSize imageSize() const { return estimate.size(); }
    // 估计图只在用户切换显示模式时生成，不改动任何测量记录。
    void rebuild(int method);
signals:
    void picked(int id);
protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
private:
    const scan::Task &source;
    QImage estimate;
    scan::Raster raster;
    scan::Series nodes;
    std::vector<scan::Segment> lines;
    QThreadPool coordinator;
    std::shared_ptr<std::atomic_bool> canceled;
    QString message;
    double value(int id) const;
    QRectF area() const;
    int hit(QPointF pos) const;
};

class Trace : public QWidget {
public:
    Trace();
    // 保存显示快照，避免补扫扩容或切换任务后悬空引用。
    std::optional<scan::Wave> ref, wave;
    void resetRange();
protected:
    void paintEvent(QPaintEvent *) override;
    void wheelEvent(QWheelEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
private:
    double first = 150, last = 350;
};

// 固定显示所选行的最新有效时差，不随单点历史版本切换。
class Profile : public QWidget {
public:
    explicit Profile(const scan::Session &s) : session(s) {
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
        setMaximumHeight(165);
    }
    int selected = -1;
protected:
    void paintEvent(QPaintEvent *) override;
private:
    const scan::Session &session;
};
