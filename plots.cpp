#include "plots.h"
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>
#include <cmath>

using namespace scan;
namespace {
QColor scale(double value)
{
    // 蓝、白、红分别对应负、零、正时差。使用固定色域，补扫时颜色不会跳动。
    const double t = std::clamp(std::abs(value)/100., 0., 1.);
    const QColor end = value < 0 ? QColor("#1262bc") : QColor("#dc422e");
    return QColor(248 + int(t*(end.red()-248)), 250 + int(t*(end.green()-250)),
                  248 + int(t*(end.blue()-248)));
}

void caption(QPainter &p, double x, double y, const QString &text)
{
    p.drawText(QRectF(x-42, y-10, 84, 20), Qt::AlignCenter, text);
}
} // namespace

PlateMap::PlateMap(const Session &s) : session(s)
{
    setMinimumSize(390, 180);
    setMouseTracking(true);
    setCursor(Qt::CrossCursor);
}

QRectF PlateMap::area() const
{
    return QRectF(rect()).adjusted(54, 13, -106, -34);
}

int PlateMap::hit(QPointF pos) const
{
    const QRectF box = area();
    if (!box.contains(pos)) return -1;
    const Grid g = session.task().grid;
    const int x = int((pos.x()-box.left())/box.width()*g.cols());
    const int y = int((box.bottom()-pos.y())/box.height()*g.rows());
    return std::min(y, g.rows()-1)*g.cols() + std::min(x, g.cols()-1);
}

void PlateMap::mousePressEvent(QMouseEvent *event)
{
    const int id = hit(event->position());
    if (id >= 0) emit picked(id);
}

void PlateMap::mouseMoveEvent(QMouseEvent *event)
{
    const int id = hit(event->position());
    if (id < 0) { QToolTip::hideText(); return; }
    const auto &t = session.task();
    QString tip = QString("X %1   Y %2 mm").arg(t.grid.x(id)).arg(t.grid.y(id));
    if (t.points[id].empty()) tip += "   未测";
    else {
        const auto &r = t.points[id].back().result;
        tip += r.valid() ? QString("   %1 ns").arg(r.delay, 0, 'f', 2) : "   待复测";
    }
    QToolTip::showText(event->globalPosition().toPoint(), tip, this);
}

void PlateMap::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    const auto &task = session.task();
    const Grid g = task.grid;
    const QRectF box = area();
    const double w = box.width()/g.cols(), h = box.height()/g.rows();
    const auto cell = [&](int id) {
        return QRectF(box.left() + (id%g.cols())*w, box.bottom()-(id/g.cols()+1)*h, w, h);
    };
    p.fillRect(box, QColor("#d7e2ed"));
    for (int id = 0; id < g.size(); ++id) {
        const auto &history = task.points[id];
        const auto r = cell(id);
        if (history.empty()) {
            p.fillRect(r.adjusted(0,0,-1,-1), QColor("#edf3f8"));
        } else if (const auto &result = history.back().result; result.valid()) {
            p.fillRect(r, mode == 2 ? QColor("#20a695") : scale(result.delay));
        } else {
            p.fillRect(r, QColor("#ffc357"));
            p.setPen(QColor("#985500"));
            p.drawLine(r.bottomLeft(), r.topRight());
        }
    }
    if (!task.measured) {
        // 空任务显示真实的蛇形路径预览，起点始终在左下角。
        QPainterPath path;
        path.moveTo(cell(0).center());
        for (int row = 0; row < g.rows(); ++row) {
            path.lineTo(cell(g.pointAt(row*g.cols())).center());
            path.lineTo(cell(g.pointAt((row+1)*g.cols()-1)).center());
        }
        p.setPen(QPen(QColor("#a4bfda"), 1.2));
        p.drawPath(path);
        p.setBrush(QColor("#1465db"));
        p.drawEllipse(cell(0).center(), 4, 4);
    }
    if (selected >= 0 && selected < g.size()) {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(Qt::white, 4));
        p.drawRect(cell(selected));
        p.setPen(QPen(QColor("#132d4d"), 2));
        p.drawRect(cell(selected));
    }
    p.setPen(QColor("#516780"));
    for (int i = 0; i < g.cols(); ++i)
        if (g.x(i)%60 == 0) caption(p, cell(i).center().x(), box.bottom()+17, QString::number(g.x(i)));
    for (int i = 0; i < g.size(); i += g.cols())
        if (g.y(i)%40 == 0) caption(p, box.left()-25, cell(i).center().y(), QString::number(g.y(i)));

    const double x = box.right()+24;
    if (mode != 2) {
        const int max = mode ? 150 : 100;
        caption(p, x+20, box.top()+5, mode ? "MPa" : "ns");
        QLinearGradient gradient(x, box.bottom(), x, box.top()+24);
        gradient.setColorAt(0, scale(-100));
        gradient.setColorAt(0.5, scale(0));
        gradient.setColorAt(1, scale(100));
        p.fillRect(QRectF(x, box.top()+24, 12, box.height()-24), gradient);
        for (int i = -2; i <= 2; ++i)
            caption(p, x+39, box.top()+24+(2-i)*(box.height()-24)/4, QString::number(i*max/2));
    } else {
        p.fillRect(QRectF(x, 24, 12, 12), QColor("#20a695"));
        caption(p, x+42, 30, "有效");
        p.fillRect(QRectF(x, 54, 12, 12), QColor("#ffc357"));
        caption(p, x+42, 60, "待复测");
    }
}

Trace::Trace()
{
    setMinimumSize(390, 120);
    setToolTip("滚轮缩放时间轴，双击恢复默认范围");
}

void Trace::wheelEvent(QWheelEvent *event)
{
    const double fraction = std::clamp((event->position().x()-52)/(width()-74.), 0., 1.);
    const double range = std::clamp((last-first)*(event->angleDelta().y()>0 ? 0.8 : 1.25), 32., 511.);
    first = std::clamp(first + fraction*(last-first-range), 0., 511.-range);
    last = first + range;
    update();
}

void Trace::mouseDoubleClickEvent(QMouseEvent *)
{
    first = 150; last = 350;
    update();
}

void Profile::paintEvent(QPaintEvent *)
{
    const auto &task = session.task();
    const Grid g = task.grid;
    if (height() < 92 || selected < 0 || selected >= g.size()) return;
    QPainter p(this);
    p.setPen(QColor("#516780"));
    p.drawText(0, 16, QString("横向剖面  ·  Y %1 mm  ·  最新 Δt").arg(g.y(selected)));
    const QRectF plot = QRectF(rect()).adjusted(37, 30, -16, -20);
    p.fillRect(plot, QColor("#f4f8fc"));
    p.drawText(QRectF(0, plot.top()-9, 34, 18), Qt::AlignLeft, "100");
    p.drawText(QRectF(0, plot.bottom()-9, 34, 18), Qt::AlignLeft, "-100");
    caption(p, plot.left(), plot.bottom()+10, "0");
    caption(p, plot.center().x(), plot.bottom()+10, "X / mm");
    caption(p, plot.right(), plot.bottom()+10, "300");
    p.setPen(QColor("#bdcddd"));
    p.drawLine(plot.left(), plot.center().y(), plot.right(), plot.center().y());
    const auto px = [&](int id) { return plot.left() + g.x(id)*plot.width()/300.; };
    p.drawLine(QPointF(px(selected), plot.top()), QPointF(px(selected), plot.bottom()));
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor("#1766d8"), 1.6));
    std::optional<QPointF> prev;
    for (int i = 0; i < g.cols(); ++i) {
        const int id = selected / g.cols() * g.cols() + i;
        const auto &history = task.points[id];
        // 未测或低质量位置断开折线，防止用插值掩盖缺失数据。
        if (history.empty() || !history.back().result.valid()) {
            prev.reset();
            continue;
        }
        const double delay = history.back().result.delay;
        const QPointF pos(px(id), plot.center().y() - delay*plot.height()/200);
        if (prev) p.drawLine(*prev, pos);
        p.drawPoint(pos);
        if (id == selected) {
            p.setBrush(Qt::white);
            p.drawEllipse(pos, 3.5, 3.5);
        }
        prev = pos;
    }
}

void Trace::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    const auto box = QRectF(rect()).adjusted(54, 11, -32, -28);
    p.fillRect(box, QColor("#102339"));
    for (int i = 0; i <= 8; ++i) {
        const double x = box.left() + box.width()*i/8;
        p.setPen(QColor("#294058"));
        p.drawLine(QPointF(x, box.top()), QPointF(x, box.bottom()));
        p.setPen(QColor("#536983"));
        if (i%2 == 0) caption(p, x, box.bottom()+14,
            QString::number((first+(last-first)*i/8)*sampleNs/1000, 'f', 2));
    }
    for (int i = -2; i <= 2; ++i) {
        const double y = box.center().y() - box.height()*i/4;
        p.setPen(QColor(i ? "#294058" : "#48637d"));
        p.drawLine(QPointF(box.left(), y), QPointF(box.right(), y));
        p.setPen(QColor("#536983"));
        caption(p, box.left()-26, y, i ? QString::number(i*8)+"k" : "0");
    }
    p.setClipRect(box);
    p.setRenderHint(QPainter::Antialiasing);
    const auto draw = [&](const Wave &samples, QColor color) {
        QPainterPath path;
        for (int i = 0; i < int(samples.size()); ++i) {
            const QPointF pos(box.left() + (i-first)/(last-first)*box.width(),
                              box.center().y() - samples[i]*box.height()/32000);
            if (i) path.lineTo(pos);
            else path.moveTo(pos);
        }
        p.setPen(QPen(color, 1.7));
        p.drawPath(path);
    };
    if (ref) draw(*ref, QColor("#ffb95e"));
    if (wave) draw(*wave, QColor("#39ddd0"));
    if (!ref) {
        p.setPen(QColor("#a7bed5"));
        p.drawText(box, Qt::AlignCenter, "开始扫查后自动采集基准波形");
    }
}
