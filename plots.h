#pragma once
#include "session.h"
#include <QWidget>

class PlateMap : public QWidget {
    Q_OBJECT
public:
    explicit PlateMap(const scan::Session &session);
    int selected = -1;
    int mode = 0;
signals:
    void picked(int id);
protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
private:
    const scan::Session &session;
    QRectF area() const;
    int hit(QPointF pos) const;
};

class Trace : public QWidget {
public:
    Trace();
    // 保存显示快照，避免补扫扩容或切换任务后悬空引用。
    std::optional<scan::Wave> ref, wave;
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
