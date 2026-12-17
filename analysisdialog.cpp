#include "analysisdialog.h"
#include "report.h"
#include "plots.h"
#include <QComboBox>
#include <QCheckBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QTabWidget>
#include <algorithm>
#include <cmath>

using namespace scan;

namespace {
// 名称、物理量和数据来源一起维护，调整下拉框顺序时无需同步修改下标判断。
struct MapLayer {
    const char *title;
    Quantity quantity;
    bool useOriginal = false; // 原始频谱也存放在重算摘要中
};
constexpr MapLayer layers[]{
    {"本版重算  ·  声时差", Quantity::Delay},
    {"同批原始  ·  声时差", Quantity::Delay, true},
    {"本版重算  ·  信号质量", Quantity::Quality},
    {"同批原始  ·  信号质量", Quantity::Quality, true},
    {"本版重算  ·  模拟应力", Quantity::Stress},
    {"应力梯度  ·  X 分量", Quantity::Dx},
    {"应力梯度  ·  Y 分量", Quantity::Dy},
    {"应力梯度  ·  幅值", Quantity::Magnitude},
    {"原始频谱  ·  主频", Quantity::Peak},
    {"原始频谱  ·  质心", Quantity::Centroid},
    {"原始频谱  ·  30–34 MHz 占比", Quantity::Band}
};
} // namespace

// 同一条原始帧在相同坐标系下与 FIR 输出叠加。单帧幅度谱与整组功率谱分开展示。
class SignalPreview final : public QWidget {
public:
    Series raw, filtered, before, after;
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(rect(), QColor("#10253e"));
        if (raw.empty()) return;
        const double half = height()/2.;
        auto plot = [&](int top, const Series &a, const Series &b, bool fft) {
            QRectF area(53, top+42, width()-78, half-73);
            double max = 1;
            for (double v : a) max = std::max(max, std::abs(v));
            for (double v : b) max = std::max(max, std::abs(v));
            const double right = fft ? 50. : (a.size()-1)*sampleNs/1000.;
            p.setPen(Qt::white);
            p.drawText(14, top+22, fft ? "单边幅度谱  ·  MHz    Hann 窗 / 幅值校正" : "时域波形  ·  μs    幅值 / ADC");
            p.setPen(QColor("#ffbd66"));
            p.drawText(width()-154, top+22, "━ 原始");
            p.setPen(QColor("#42e1ce"));
            p.drawText(width()-81, top+22, "━ 处理");
            for (int i = 0; i <= 4; ++i) {
                const double x = area.left()+area.width()*i/4;
                const double y = area.top()+area.height()*i/4;
                p.setPen(QColor("#2f4762"));
                p.drawLine(QPointF(x, area.top()), QPointF(x, area.bottom()));
                p.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
                p.setPen(QColor("#bad2e8"));
                p.drawText(QRectF(x-24, area.bottom()+4, 48, 20), Qt::AlignCenter,
                           QString::number(i*right/4, 'f', fft ? 1 : 2));
                if (!(i%2)) p.drawText(QRectF(0,y-10,49,20),Qt::AlignCenter,
                    QString::number(max*(1.-i/(fft ? 4. : 2.)), 'f', 0));
            }
            const auto draw = [&](const Series &data, QColor color) {
                QPainterPath path;
                for (size_t i = 0; i < data.size(); ++i) {
                    const double v = data[i]/max;
                    const QPointF pos(area.left()+i*area.width()/(data.size()-1),
                                      area.bottom()-(fft ? v : (v+1)/2)*area.height());
                    if (i) path.lineTo(pos);
                    else path.moveTo(pos);
                }
                p.setPen(QPen(color, 1.25));
                p.drawPath(path);
            };
            draw(a, QColor("#ffbd66"));
            draw(b, QColor("#42e1ce"));
        };
        plot(0, raw, filtered, false);
        plot(int(half), before, after, true);
    }
};

AnalysisDialog::AnalysisDialog(Session &s, int selected, QWidget *parent)
    : QDialog(parent), session(s)
{
    const auto &t = s.task();
    setWindowTitle(QString("离线分析  ·  %1  /  %2 点 × %3 帧  ·  仿真").arg(t.name)
                   .arg(t.spec.length).arg(t.spec.repeats));
    resize(1080, 668);
    setMinimumSize(890, 568);
    setStyleSheet("QDialog {background:#edf2f7} QTabBar::tab {padding:7px 14px}"
                  "QTableWidget {background:white;alternate-background-color:#f3f7fc}");
    auto *layout = new QVBoxLayout(this);
    auto *body = new QHBoxLayout;
    layout->addLayout(body, 1);
    auto *left = new QVBoxLayout;
    body->addLayout(left);
    controls = new QWidget;
    controls->setFixedWidth(248);
    auto *form = new QFormLayout(controls);
    form->setContentsMargins(4,8,8,8);
    form->setSpacing(9);
    point = new QComboBox;
    point->setObjectName("previewPoint");
    frame = new QComboBox;
    for (int i = 0; i < t.grid.size(); ++i)
        if (!t.points[i].empty()) point->addItem("P"+QString::number(i+1), i);
    point->setCurrentIndex(std::max(0,point->findData(selected)));
    for (int i = 1; i <= t.spec.repeats; ++i) frame->addItem(QString("第 %1 帧").arg(i));
    form->addRow("测点",point);
    form->addRow("重复帧",frame);
    filter = new QComboBox;
    filter->setObjectName("fir");
    filter->addItem("关闭 FIR",0);
    for (int hz : {8,12,16,20}) filter->addItem(QString("%1 MHz 低通").arg(hz), hz);
    form->addRow("滤波",filter);
    const auto spin = [&](QString title, int min, int max) {
        auto *box = new QSpinBox;
        box->setRange(min,max);
        box->setKeyboardTracking(false);
        form->addRow(title,box);
        return box;
    };
    begin = spin("起点 / 样本",1,t.spec.length-1);
    widthBox = spin("窗长 / 样本",32,t.spec.length);
    radius = spin("半径 / 样本",1,256);
    threshold = new QDoubleSpinBox;
    threshold->setRange(.01,1.);
    threshold->setSingleStep(.01);
    form->addRow("相关阈值",threshold);
    threads = new QComboBox;
    for (int n : {1,2,4,8}) threads->addItem(QString::number(n)+" 线程", n);
    threads->setCurrentIndex(2);
    form->addRow("批量计算",threads);
    setParameters(Settings::defaults(t.spec.length));
    left->addWidget(controls);
    left->addWidget(details = new QLabel);
    details->setWordWrap(true);
    details->setFixedWidth(240);
    left->addStretch();
    left->addWidget(run = new QPushButton("整板重算"));
    run->setObjectName("primary");
    body->addWidget(tabs = new QTabWidget, 1);
    tabs->addTab(chart = new SignalPreview, "单帧预览");
    auto *page = new QWidget;
    auto *results = new QVBoxLayout(page);
    auto *top = new QHBoxLayout;
    top->addWidget(version = new QComboBox, 1);
    top->addWidget(save = new QPushButton("导出对比 CSV"));
    results->addLayout(top);
    results->addWidget(summary = new QLabel);
    summary->setWordWrap(true);
    results->addWidget(table = new QTableWidget(0,10), 1);
    table->setHorizontalHeaderLabels({"测点","尝试","原始 ns","重算 ns","差值 ns","有效帧","标准差 ns",
        "主频 MHz","质心 MHz","30–34 MHz %"});
    table->verticalHeader()->hide();
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->horizontalHeader()->setStretchLastSection(true);
    table->setToolTip("最后三列来自全部重复帧的原始功率谱，含未通过时差判定的帧。");
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setAlternatingRowColors(true);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    tabs->addTab(page, "版本对比");
    auto *spatial = new QWidget;
    auto *mapLayout = new QVBoxLayout(spatial);
    auto *tools = new QHBoxLayout;
    mapLayout->addLayout(tools);
    tools->addWidget(mapSource = new QComboBox,1);
    mapSource->setObjectName("quantity");
    for (const auto &layer : layers) mapSource->addItem(layer.title);
    tools->addWidget(method = new QComboBox);
    method->setObjectName("interpolation");
    method->addItems({"离散测点","双线性","局部 IDW"});
    tools->addWidget(resolution = new QComboBox);
    resolution->setObjectName("resolution");
    for (int d : {2,4,8,16})
        resolution->addItem(QString("%1 × %2").arg(300*d+1).arg(200*d+1),d);
    tools->addWidget(lines = new QCheckBox("等值线"));
    lines->setToolTip("按测点绘制 −50、0、+50 MPa 等值线，适用于离散图和双线性图");
    mapLayout->addWidget(map = new PlateMap(field), 1);
    mapLayout->addWidget(hint = new QLabel);
    hint->setWordWrap(true);
    connect(method,&QComboBox::currentIndexChanged,this,&AnalysisDialog::updateField);
    connect(resolution,&QComboBox::currentIndexChanged,this,&AnalysisDialog::updateField);
    connect(threads,&QComboBox::currentIndexChanged,this,&AnalysisDialog::updateField);
    connect(lines,&QCheckBox::toggled,this,[this](bool checked) {
        map->isolines = checked && lines->isEnabled();
        if (!method->currentIndex()) map->rebuild(0);
        else map->update();
    });
    tabs->addTab(spatial, "分析分布图");
    connect(mapSource,&QComboBox::currentIndexChanged,this,&AnalysisDialog::updateField);
    connect(map,&PlateMap::picked,this,[this](int id) {
        if (!controls->isEnabled() || field.points[id].empty()) return;
        point->setCurrentIndex(point->findData(id));
        tabs->setCurrentIndex(0);
    });
    layout->addWidget(progress = new QProgressBar);
    progress->setRange(0,t.measured);
    progress->setFixedHeight(6);
    progress->setTextVisible(false);
    progress->setValue(0);
    layout->addWidget(status = new QLabel("单帧预览不写库。整板重算取各点最新一次尝试，独立保存，不覆盖原结果。"));
    connect(run,&QPushButton::clicked,this,&AnalysisDialog::start);
    connect(&s,&Session::progress,progress,&QProgressBar::setValue);
    connect(&s,&Session::analyzed,this,&AnalysisDialog::done);
    for (auto *box : {point,frame,filter})
        connect(box,&QComboBox::currentIndexChanged,this,&AnalysisDialog::preview);
    for (auto *box : {begin,widthBox,radius})
        connect(box,&QSpinBox::valueChanged,this,&AnalysisDialog::preview);
    connect(threshold,&QDoubleSpinBox::valueChanged,this,&AnalysisDialog::preview);
    connect(version,&QComboBox::activated,this,[this](int index) {
        if (session.viewVersion(version->itemData(index).toLongLong())) showVersion();
        else { status->setText("版本校验失败"); listVersions(); }
    });
    connect(table,&QTableWidget::cellDoubleClicked,this,[this](int row, int) {
        if (!controls->isEnabled()) return;
        point->setCurrentIndex(point->findData(session.analysis().rows[row].point));
        tabs->setCurrentIndex(0);
        preview();
    });
    connect(save,&QPushButton::clicked,this,[this] {
        const QString path = QFileDialog::getSaveFileName(this,"保存对比明细",
            QString("PlateScan-%1-analysis-%2.csv").arg(session.task().key).arg(session.analysis().key),
            "CSV (*.csv)");
        if (path.isEmpty()) return;
        const auto error = writeComparison(session,path);
        status->setText(error.isEmpty() ? "已导出对比明细" : error);
    });
    listVersions();
    if (!session.analysis().key && version->count())
        session.viewVersion(version->currentData().toLongLong());
    showVersion();
}

void AnalysisDialog::setParameters(Settings p)
{
    const QSignalBlocker b(begin), w(widthBox), r(radius), t(threshold), f(filter);
    begin->setValue(p.begin);
    widthBox->setValue(p.width);
    radius->setValue(p.radius);
    threshold->setValue(p.threshold);
    filter->setCurrentIndex(std::max(0,filter->findData(int(p.cutoff))));
}

Settings AnalysisDialog::parameters() const
{
    return {begin->value(),widthBox->value(),radius->value(),threshold->value(),filter->currentData().toDouble()};
}

void AnalysisDialog::preview()
{
    const auto &t = session.task();
    const auto config = parameters();
    const int id = point->currentData().toInt();
    if (!t.reference || id < 0 || id >= t.grid.size() || t.points[id].empty()) return;
    int attempt = int(t.points[id].size());
    // 旧版本的点始终预览该版本绑定的原始尝试，独立于后续补扫。
    for (const auto &row : session.analysis().rows)
        if (row.point == id) { attempt = row.attempt; break; }
    const auto raw = session.frame(id,attempt,frame->currentIndex());
    chart->raw.clear();
    chart->update();
    const bool valid = config.valid(t.spec.length) && !raw.empty();
    run->setEnabled(valid);
    if (!valid) {
        details->setText(raw.empty() ? "原始数据读取失败" : "窗口两侧均须留足搜索半径。");
        return;
    }
    chart->raw = scan::filter(raw,0);
    chart->filtered = scan::filter(raw,config.cutoff);
    chart->before = spectrum(chart->raw);
    chart->after = spectrum(chart->filtered);
    auto peak = [](const Series &v) {
        const auto k = std::max_element(v.begin()+1,v.end())-v.begin();
        return QString::number(50.*k/(v.size()-1),'f',2);
    };
    auto result = [&](Settings p) {
        const auto r = scan::analyze(*t.reference, raw, p);
        return r.valid() ? QString::number(r.delay,'f',3)+" ns" : qualityText(r.quality);
    };
    details->setText(QString("第 %1 次尝试  ·  单帧\n主峰 %2 → %3 MHz\n原始 %4\n预览 %5")
        .arg(attempt).arg(peak(chart->before),peak(chart->after),
                          result(Settings::defaults(t.spec.length)),result(config)));
}

void AnalysisDialog::start()
{
    if (session.state() == Session::Analyzing) {
        session.cancel();
        run->setEnabled(false);
        status->setText("正在结束当前批次…");
        return;
    }
    clock.start();
    if (!session.reanalyze(parameters(),threads->currentData().toInt())) return;
    controls->setEnabled(false);
    version->setEnabled(false);
    save->setEnabled(false);
    run->setText("取消重算");
    progress->setValue(0);
    status->setText("正在按测点重算，历史版本仍可查看…");
}

void AnalysisDialog::reject()
{
    if (session.state() == Session::Analyzing) { start(); return; }
    QDialog::reject();
}

void AnalysisDialog::done(const QString &error)
{
    const auto ms = clock.elapsed();
    controls->setEnabled(true);
    version->setEnabled(true);
    save->setEnabled(session.analysis().key != 0);
    run->setText("整板重算");
    run->setEnabled(true);
    if (!error.isEmpty()) { status->setText(error); progress->setValue(0); return; }
    progress->setValue(progress->maximum());
    status->setText(QString("已保存  ·  %1 点  ·  %2 ms（含读取与提交）  ·  双击对比行检查波形")
                    .arg(session.task().measured).arg(ms));
    listVersions();
    showVersion();
    tabs->setCurrentIndex(1);
}

void AnalysisDialog::listVersions()
{
    version->clear();
    for (const auto &[key,date] : session.versions())
        version->addItem(QString("分析 #%1    %2").arg(key).arg(date),key);
    version->setCurrentIndex(std::max(0,version->findData(session.analysis().key)));
}

void AnalysisDialog::showVersion()
{
    const auto &job = session.analysis();
    tabs->setTabEnabled(2,job.key != 0);
    save->setEnabled(job.key != 0);
    if (!job.key) { summary->setText("暂无已保存的分析版本"); preview(); return; }
    setParameters(job.settings);
    const QSignalBlocker blocker(threads);
    threads->setCurrentIndex(std::max(0,threads->findData(job.threads)));
    updateField();
    preview();
    int lost = 0, gained = 0, maxId = -1;
    double largest = -1;
    table->setRowCount(int(job.rows.size()));
    int i = 0;
    const auto show = [](const Result &r) {
        return r.valid() ? QString::number(r.delay,'f',3) : qualityText(r.quality);
    };
    for (const auto &row : job.rows) {
        const auto &a = row.original.result, &b = row.revised.result;
        lost += a.valid() && !b.valid();
        gained += !a.valid() && b.valid();
        QString delta = "—";
        if (a.valid() && b.valid()) {
            delta = QString::number(b.delay-a.delay,'f',4);
            const auto diff = std::abs(b.delay-a.delay);
            if (diff > largest) { largest = diff; maxId = row.point; }
        }
        QStringList cells{"P"+QString::number(row.point+1),QString::number(row.attempt),show(a),show(b),
            delta,QString::number(row.revised.accepted),row.revised.accepted > 1 ?
            QString::number(row.revised.deviation,'f',3) : "—"};
        const auto &f = row.revised.frequency;
        for (double v : {f.peak,f.centroid,f.band})
            cells << (f.available() ? QString::number(v,'f',3) : "—");
        int col = 0;
        for (const auto &v : cells) {
            auto *item = new QTableWidgetItem(v);
            if (a.valid() != b.valid()) item->setForeground(QColor(b.valid() ? "#007565" : "#ae4807"));
            table->setItem(i,col++,item);
        }
        ++i;
    }
    const auto &p = job.settings;
    summary->setText(QString("已保存参数   窗 [%1, %2)   ±%3   阈值 %4   FIR %5\n恢复 %6 点   新增可疑 %7 点   %8")
        .arg(p.begin).arg(p.begin+p.width).arg(p.radius).arg(p.threshold)
        .arg(p.cutoff ? QString::number(p.cutoff)+" MHz" : "关").arg(gained).arg(lost)
        .arg(maxId < 0 ? "无共同有效点" : QString("最大变化 P%1  ·  %2 ns").arg(maxId+1).arg(largest,0,'f',4)));
}

void AnalysisDialog::updateField()
{
    const int index = mapSource->currentIndex();
    if (index < 0 || index >= int(std::size(layers))) return;
    const auto &layer = layers[index];
    // 只用快照内的尝试号与摘要，补扫后再打开旧分析也不会混入新数据。
    field = Task(session.task().grid.step);
    const auto &job = session.analysis();
    for (const auto &row : job.rows)
        field.append(row.point, layer.useOriginal ? row.original : row.revised);
    map->mode = layer.quantity;
    const bool spectral = map->mode >= Quantity::Peak;
    method->setEnabled(map->mode != Quantity::Quality && (!spectral || job.hasSpectrum));
    const int interpolation = method->isEnabled() ? method->currentIndex() : 0;
    resolution->setEnabled(interpolation != 0);
    lines->setEnabled(map->mode == Quantity::Stress && interpolation != 2);
    if (!lines->isEnabled()) {
        const QSignalBlocker blocker(lines);
        lines->setChecked(false);
    }
    map->isolines = lines->isChecked();
    map->density = resolution->currentData().toInt();
    map->threads = threads->currentData().toInt();
    map->rebuild(interpolation);
    if (spectral)
        hint->setText(job.hasSpectrum ? "原始各帧功率谱汇总，含时差无效帧。点击测点查看原始波形。"
                                      : "此旧版本未保存频谱，请重新执行整板重算。");
    else if (map->mode == Quantity::Stress)
        hint->setText("模拟换算 1.5 MPa/ns    等值线 −50、0、+50 MPa    黄斜线为无效点");
    else if (map->mode >= Quantity::Dx)
        hint->setText("实测网格差分  ·  板边单边差分    灰色为邻点不足    黄斜线为无效点");
    else hint->setText("坐标 / mm    黄斜线为无效点    点击测点检查该版输入");
}
