#include "plots.h"
#include "parallel.h"
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>
#include <cmath>
#include <limits>

using namespace scan;
namespace {
struct Legend {
    double limit;
    bool positive;
    const char *unit;
    QColor color(double value) const {
        if (!std::isfinite(value)) return QColor(209,220,230);
        const double t = std::clamp(std::abs(value)/limit,0.,1.);
        const QColor end = value < 0 ? QColor(18,98,188) : QColor(220,66,46);
        return QColor(248+int(t*(end.red()-248)),250+int(t*(end.green()-250)),
                      248+int(t*(end.blue()-248)));
    }
};

Legend legend(Quantity q)
{
    switch (q) {
    case Quantity::Stress: return {150,false,"MPa"};
    case Quantity::Dx: case Quantity::Dy: return {4,false,"MPa/mm"};
    case Quantity::Magnitude: return {4,true,"MPa/mm"};
    case Quantity::Peak: case Quantity::Centroid: return {50,true,"MHz"};
    case Quantity::Band: return {100,true,"%"};
    default: return {100,false,"ns"};
    }
}

// 图像只在协调线程分配一次，工作线程写互不交叠的行，避免并发调用 QImage 的可写接口。
QImage colorize(const Raster &r, Legend scale, int threads, const std::atomic_bool &cancel)
{
    if (r.values.empty() || cancel) return {};
    QImage image(r.width,r.height,QImage::Format_RGB32);
    if (image.isNull()) return {};
    QRgb *pixels = reinterpret_cast<QRgb *>(image.bits());
    const int stride = int(image.bytesPerLine()/sizeof(QRgb));
    const bool ok = parallelFor(r.height,threads,cancel,[&](int y) {
        auto *line = pixels+(r.height-1-y)*stride;
        for (int x = 0; x < r.width; ++x) line[x] = scale.color(r.values[y*r.width+x]).rgb();
    });
    return ok ? image : QImage{};
}

void caption(QPainter &p, double x, double y, const QString &text)
{
    p.drawText(QRectF(x-42, y-10, 84, 20), Qt::AlignCenter, text);
}
} // namespace

PlateMap::PlateMap(const Task &task) : source(task)
{
    coordinator.setMaxThreadCount(1);
    setMinimumSize(390, 180);
    setMouseTracking(true);
    setCursor(Qt::CrossCursor);
}

PlateMap::~PlateMap()
{
    if (canceled) *canceled = true;
    coordinator.clear();
    coordinator.waitForDone(); // 等待最后一次回调投递，Qt 随对象释放尚未派发的事件
}

double PlateMap::value(int id) const
{
    if (source.points[id].empty()) return NAN;
    const auto &r = source.points[id].back();
    if (mode >= Quantity::Peak) {
        if (!r.frequency.available()) return NAN;
        return mode == Quantity::Peak ? r.frequency.peak :
               mode == Quantity::Centroid ? r.frequency.centroid : r.frequency.band;
    }
    if (!r.result.valid()) return NAN;
    return mode == Quantity::Delay || mode == Quantity::Quality ?
        r.result.delay : r.result.delay*demoFactor;
}

QRectF PlateMap::area() const
{
    return QRectF(rect()).adjusted(54, 13, -106, -34);
}

int PlateMap::hit(QPointF pos) const
{
    const QRectF box = area();
    if (!box.contains(pos)) return -1;
    const Grid g = source.grid;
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
    const auto &t = source;
    QString tip = QString("X %1   Y %2 mm").arg(t.grid.x(id)).arg(t.grid.y(id));
    if (t.points[id].empty()) tip += "   未测";
    else {
        const double v = nodes.empty() ? value(id) : nodes[id];
        tip += std::isfinite(v) ? QString("   %1 %2").arg(v,0,'f',3).arg(legend(mode).unit) : "   无有效值";
        if (!raster.values.empty()) {
            const auto box = area();
            const double x = (event->position().x()-box.left())/box.width()*t.grid.cols()-.5;
            const double y = (box.bottom()-event->position().y())/box.height()*t.grid.rows()-.5;
            if (x >= 0 && y >= 0 && x <= t.grid.cols()-1 && y <= t.grid.rows()-1) {
                const auto index = qRound(y*density*t.grid.step)*raster.width+qRound(x*density*t.grid.step);
                const float z = raster.values[index];
                if (std::isfinite(z)) tip += QString("\n光标估计值   %1 %2").arg(z,0,'f',3).arg(legend(mode).unit);
            }
        }
    }
    QToolTip::showText(event->globalPosition().toPoint(), tip, this);
}

void PlateMap::rebuild(int method)
{
    if (canceled) *canceled = true;
    coordinator.clear();
    estimate = {};
    raster = {};
    nodes.clear();
    lines.clear();
    message.clear();
    update();
    if (!source.measured || mode == Quantity::Quality) return;
    const Grid g = source.grid;
    if (!method && (mode == Quantity::Delay || mode == Quantity::Stress) && !isolines) return;
    nodes.resize(g.size());
    for (int id = 0; id < g.size(); ++id) nodes[id] = value(id);
    if (mode >= Quantity::Dx && mode <= Quantity::Magnitude) nodes = gradient(g,nodes,mode);
    if (mode == Quantity::Stress) {
        for (double level : {-50.,0.,50.}) {
            const auto part = contours(g,nodes,level);
            lines.insert(lines.end(),part.begin(),part.end());
        }
    }
    if (!method) return;
    // 后台只读取快照。快速切换时丢弃旧作业，包含已经排队、尚未送达的旧结果。
    canceled = std::make_shared<std::atomic_bool>(false);
    message = "重建中…";
    coordinator.start([this, stop=canceled, g, data=nodes, method, d=density,
                       count=threads, colors=legend(mode)] {
        Raster grid;
        QImage image;
        try {
            grid = reconstruct(g,data,method == 2,d,count,*stop);
            image = colorize(grid,colors,count,*stop);
        } catch (const std::exception &) {
            image = {};
        }
        if (*stop) return;
        QMetaObject::invokeMethod(this,[this,stop,grid=std::move(grid),image=std::move(image)]() mutable {
            if (*stop) return;
            message = image.isNull() ? "重建失败，请降低分辨率" : "";
            if (!image.isNull()) raster = std::move(grid);
            estimate = std::move(image);
            update();
        },Qt::QueuedConnection);
    });
}

void PlateMap::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    const auto &task = source;
    const Grid g = task.grid;
    const QRectF box = area();
    const double w = box.width()/g.cols(), h = box.height()/g.rows();
    const auto cell = [&](int id) {
        return QRectF(box.left() + (id%g.cols())*w, box.bottom()-(id/g.cols()+1)*h, w, h);
    };
    p.fillRect(box, QColor("#d7e2ed"));
    const Legend colors = legend(mode);
    const bool smooth = !estimate.isNull();
    if (smooth) p.drawImage(box.adjusted(w/2,h/2,-w/2,-h/2), estimate);
    for (int id = 0; id < g.size(); ++id) {
        const auto &history = task.points[id];
        const auto r = cell(id);
        if (history.empty()) {
            p.fillRect(r.adjusted(0,0,-1,-1), QColor("#edf3f8"));
        } else if (history.back().result.valid() || mode >= Quantity::Peak) {
            if (smooth) {
                p.setPen(QColor(12, 55, 92, 90));
                p.drawPoint(r.center());
            } else p.fillRect(r, mode == Quantity::Quality ? QColor("#20a695") :
                              colors.color(nodes.empty() ? value(id) : nodes[id]));
        } else {
            p.fillRect(r, QColor("#ffc357"));
            p.setPen(QColor("#985500"));
            p.drawLine(r.bottomLeft(), r.topRight());
        }
    }
    if (isolines && mode == Quantity::Stress) {
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor("#243e59"),1.3));
        const auto origin = cell(0).center();
        for (auto l : lines)
            p.drawLine(origin+QPointF(w*l.x1,-h*l.y1),origin+QPointF(w*l.x2,-h*l.y2));
        p.restore();
    }
    if (!message.isEmpty()) {
        p.setPen(QColor("#122d47"));
        p.setBackground(Qt::white);
        p.setBackgroundMode(Qt::OpaqueMode);
        p.drawText(box,Qt::AlignCenter,message);
        p.setBackgroundMode(Qt::TransparentMode);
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
    if (mode != Quantity::Quality) {
        const double low = colors.positive ? 0 : -colors.limit;
        caption(p,x+20,box.top()+5,colors.unit);
        QLinearGradient ramp(x, box.bottom(), x, box.top()+24);
        ramp.setColorAt(0,colors.color(low));
        if (!colors.positive) ramp.setColorAt(.5,colors.color(0));
        ramp.setColorAt(1,colors.color(colors.limit));
        p.fillRect(QRectF(x, box.top()+24, 12, box.height()-24), ramp);
        for (int i = 0; i <= 4; ++i)
            caption(p,x+42,box.bottom()-i*(box.height()-24)/4,
                    QString::number(low+i*(colors.limit-low)/4));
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
    const double limit = ref ? double(ref->size()-1) : 511.;
    const double fraction = std::clamp((event->position().x()-52)/(width()-74.), 0., 1.);
    const double range = std::clamp((last-first)*(event->angleDelta().y()>0 ? 0.8 : 1.25), 32., limit);
    first = std::clamp(first + fraction*(last-first-range), 0., limit-range);
    last = first + range;
    update();
}

void Trace::mouseDoubleClickEvent(QMouseEvent *)
{
    resetRange();
}

void Trace::resetRange()
{
    const bool longFrame = ref && ref->size() == 4096;
    first = longFrame ? 980 : 150;
    last = longFrame ? 3116 : 350;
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
        const double dx = box.width()/(last-first);
        const int end = std::min(int(samples.size()), int(std::ceil(last))+1);
        // 缩小长帧时，每列保留上下极值，避免跳采样漏掉窄脉冲。
        for (int i = int(first); i < end;) {
            const int col = int((i-first)*dx);
            int j = i+1;
            while (j < end && int((j-first)*dx) == col) ++j;
            auto [lo, hi] = std::minmax_element(samples.begin()+i, samples.begin()+j);
            if (lo > hi) std::swap(lo, hi);
            for (auto it : {lo, hi}) {
                const QPointF pos(box.left() + ((it-samples.begin())-first)*dx,
                                  box.center().y() - *it*box.height()/32000);
                if (path.elementCount()) path.lineTo(pos);
                else path.moveTo(pos);
                if (lo == hi) break;
            }
            i = j;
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
