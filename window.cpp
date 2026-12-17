#include "window.h"
#include "plots.h"
#include "report.h"
#include "analysisdialog.h"
#include <QComboBox>
#include <QDateTime>
#include <QFileDialog>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
#include <QVBoxLayout>

using namespace scan;
namespace {
QLabel *label(const QString &text, const char *kind = "muted")
{
    auto *item = new QLabel(text);
    item->setTextFormat(Qt::PlainText);
    item->setObjectName(kind);
    return item;
}

QVBoxLayout *card(QBoxLayout *parent, int stretch = 0)
{
    auto *frame = new QFrame;
    frame->setObjectName("card");
    parent->addWidget(frame, stretch);
    auto *layout = new QVBoxLayout(frame);
    layout->setContentsMargins(16, 12, 16, 12);
    layout->setSpacing(9);
    return layout;
}

QHBoxLayout *row(QVBoxLayout *layout, const QString &title, const char *kind = "title")
{
    auto *line = new QHBoxLayout;
    layout->addLayout(line);
    line->addWidget(label(title, kind));
    line->addStretch();
    return line;
}

} // namespace

Window::Window(Session &s) : session(s)
{
    setWindowTitle("PlateScan  ·  板材超声扫查工作站");
    resize(QSize(1180, 800).boundedTo(screen()->availableGeometry().size() - QSize(30, 65)));
    setStyleSheet(R"(
        QWidget { color:#1b324d; font-size:13px; }
        QMainWindow { background:#edf2f7; }
        QFrame#card { background:white; border:1px solid #d9e2ec; border-radius:10px; }
        QFrame#header { background:#10253e; }
        #brand { color:white; font-size:21px; font-weight:700; }
        #subtitle { color:#c4d6e9; font-size:14px; }
        #badge { color:#73e3d5; background:#163d50; padding:5px 10px; border-radius:5px; }
        #title { font-size:15px; font-weight:600; }
        #muted { color:#566e86; }
        #value { font-size:22px; font-weight:600; color:#145bc2; }
        QPushButton, QComboBox, QLineEdit { background:white; border:1px solid #cbd7e4;
            border-radius:5px; padding:5px 10px; min-height:20px; }
        QPushButton:hover { background:#edf5ff; border-color:#7ba8e7; }
        QPushButton:pressed { background:#d0e5ff; }
        QPushButton#primary { background:#1766d8; color:white; font-weight:600; min-height:28px; border:0; }
        QPushButton#primary:hover { background:#1359bc; }
        QFrame#header QPushButton { color:white; background:#213d5c; border-color:#395676; }
        QFrame#header QPushButton:hover { background:#345574; }
        QPushButton:disabled, QComboBox:disabled, QLineEdit:disabled, QPushButton#primary:disabled,
        QFrame#header QPushButton:disabled { color:#8497ac; background:#e5ebf2; border-color:transparent; }
        QProgressBar { background:#e5edf6; border:0; border-radius:4px; }
        QProgressBar::chunk { background:#168c88; border-radius:4px; }
        QToolTip { color:white; background:#173350; padding:4px; }
    )");
    auto *root = new QWidget;
    setCentralWidget(root);
    auto *layout = new QVBoxLayout(root);
    layout->setContentsMargins(0,0,0,0);
    layout->setSpacing(0);
    auto *header = new QFrame;
    header->setObjectName("header");
    auto *nav = new QHBoxLayout(header);
    nav->setContentsMargins(20, 12, 18, 12);
    nav->setSpacing(12);
    nav->addWidget(label("PlateScan", "brand"));
    nav->addWidget(label("板材超声扫查", "subtitle"));
    nav->addWidget(label("仿真模式", "badge"));
    nav->addStretch();
    nav->addWidget(fresh = new QPushButton("＋ 新建任务"));
    nav->addWidget(archive = new QPushButton("历史记录"));
    nav->addWidget(analyze = new QPushButton("离线分析"));
    analyze->setObjectName("offline");
    nav->addWidget(save = new QPushButton("导出"));
    auto *menu = new QMenu(save);
    menu->addAction("测点明细  CSV", this, [this] { exportFile(false); });
    menu->addAction("检测摘要  PDF", this, [this] { exportFile(true); });
    save->setMenu(menu);
    layout->addWidget(header);

    auto *body = new QHBoxLayout;
    body->setContentsMargins(16, 14, 16, 0);
    body->setSpacing(14);
    layout->addLayout(body, 1);
    auto *left = new QVBoxLayout;
    auto *right = new QVBoxLayout;
    left->setSpacing(12);
    right->setSpacing(12);
    body->addLayout(left, 1);
    auto *rail = new QWidget;
    rail->setFixedWidth(284);
    rail->setLayout(right);
    right->setContentsMargins(0,0,0,0);
    body->addWidget(rail);

    auto *panel = card(left, 5);
    auto *top = row(panel, "测点分布");
    top->addWidget(label("mm  ·  黄斜线待复测"));
    top->addWidget(layer = new QComboBox);
    layer->addItems({"原始测点", "双线性估计", "局部 IDW 估计"});
    layer->setToolTip("仅供趋势观察，缺测区域留空。报告始终输出离散测点。");
    map = new PlateMap(session.task());
    connect(layer, &QComboBox::currentIndexChanged, map, &PlateMap::rebuild);
    top->addWidget(mode = new QComboBox);
    mode->addItems({"声时差   Δt", "模拟应力", "信号质量"});
    panel->addWidget(map, 1);
    panel = card(left, 3);
    top = row(panel, "A 扫波形");
    top->addWidget(label("幅值 / ADC    时间 / μs      滚轮缩放 · 双击复位"));
    auto *legend = new QLabel("<b style='color:#b76b08'>━ 基准</b>　<b style='color:#07877e'>━ 实测</b>");
    top->addWidget(legend);
    panel->addWidget(trace = new Trace, 1);

    panel = card(right);
    row(panel, "检测任务")->addWidget(state = label("待机"));
    panel->addWidget(name = new QLineEdit);
    name->setPlaceholderText("工件编号");
    name->setMaxLength(48);
    row(panel, "区域  300 × 200 mm", "muted")->addWidget(step = new QComboBox);
    for (int mm : {5,10,20}) step->addItem(QString("步距 %1 mm").arg(mm), mm);
    step->setCurrentIndex(1);
    panel->addWidget(sampling = new QComboBox);
    sampling->setObjectName("sampling");
    for (bool noise : {false, true})
        for (int n : {512, 4096})
            for (int count : {1, 4, 8})
                sampling->addItem(QString("%1 点 × %2 帧   ·   %3").arg(n).arg(count)
                    .arg(noise ? "32 MHz 干扰" : "常规"), QVariant::fromValue(Spec{n,count,noise}));
    panel->addWidget(progress = label(""));
    panel->addWidget(bar = new QProgressBar);
    bar->setFixedHeight(8);
    bar->setTextVisible(false);
    panel->addWidget(start = new QPushButton);
    start->setObjectName("primary");
    panel->addWidget(link = new QPushButton("断开模拟设备"));
    link->setToolTip("模拟通信中断，已保存的测点不会丢失");

    panel = card(right, 1);
    row(panel, "测点详情")->addWidget(attempt = new QComboBox);
    panel->addWidget(point = label(""));
    panel->addWidget(delay = label("", "value"));
    panel->addWidget(quality = label(""));
    panel->addWidget(profile = new Profile(session), 1);
    panel->addWidget(retry = new QPushButton("复测选中点"));
    retry->setObjectName("repeatPoint");
    attempt->setObjectName("attempt");
    step->setObjectName("step");
    link->setObjectName("disconnect");
    panel->addWidget(label("演示系数  1.5 MPa/ns  ·  仅供仿真"));
    layout->addWidget(info = label(""));
    // 长文件路径不应撑大主窗口。提示全文仍可通过悬停查看。
    info->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    info->setContentsMargins(20, 8, 20, 9);

    connect(&s, &Session::changed, this, &Window::refresh);
    connect(&s, &Session::notice, this, [this](const QString &text) {
        info->setText(text);
        info->setToolTip(text);
    });
    connect(map, &PlateMap::picked, this, &Window::select);
    connect(attempt, &QComboBox::currentIndexChanged, this, &Window::showResult);
    connect(mode, &QComboBox::currentIndexChanged, this, [this](int i) {
        map->mode = scan::Quantity(i);
        if (i != 2) map->rebuild(layer->currentIndex());
        if (i == 2) layer->setCurrentIndex(0);
        layer->setEnabled(i != 2 && session.state() == Session::Idle && session.task().measured);
        map->update();
    });
    const auto configure = [this] {
        session.reset(step->currentData().toInt(), sampling->currentData().value<Spec>());
    };
    connect(step, &QComboBox::activated, this, configure);
    connect(sampling, &QComboBox::activated, this, configure);
    connect(fresh, &QPushButton::clicked, this, [this] {
        name->setText(QDateTime::currentDateTime().toString("'PL-'yyMMdd-HHmmss"));
        session.reset(step->currentData().toInt(), sampling->currentData().value<Spec>());
        info->setText("就绪   ·   首次启动自动连接本机 TCP 模拟器，采集基准后逐点扫查");
    });
    connect(start, &QPushButton::clicked, this, [this] {
        if (session.state() == Session::Loading) { session.cancel(); return; }
        if (session.state() == Session::Idle) session.start(name->text());
        else session.pause();
    });
    connect(link, &QPushButton::clicked, &s, &Session::breakLink);
    connect(retry, &QPushButton::clicked, this, [this] { session.start({}, selected); });
    connect(archive, &QPushButton::clicked, this, &Window::browse);
    connect(&s, &Session::loaded, this, &Window::loaded);
    connect(analyze, &QPushButton::clicked, this, [this] {
        AnalysisDialog dialog(session, selected, this);
        dialog.exec();
        info->setText("离线分析已关闭   ·   当前显示原始测量");
    });
    fresh->click();
}

void Window::refresh(int latest)
{
    const auto &t = session.task();
    info->setToolTip({});
    const bool idle = session.state() == Session::Idle;
    const bool loading = session.state() == Session::Loading;
    const bool offline = session.state() == Session::Analyzing;
    const int total = t.grid.size();
    if (!t.key) selected = -1;
    name->setEnabled(idle && !t.key);
    step->setEnabled(idle && !t.key);
    sampling->setEnabled(idle && !t.key);
    analyze->setEnabled(idle && t.measured);
    if (!idle || latest >= 0 || !t.key) layer->setCurrentIndex(0);
    layer->setEnabled(idle && t.measured && mode->currentIndex() != 2);
    fresh->setEnabled(idle);
    archive->setEnabled(idle);
    save->setEnabled(idle && t.measured);
    link->setEnabled(session.connected() && !offline && !loading);
    state->setText(!idle ? (session.state() == Session::Connecting ? "连接中" : "采集中") :
        t.good == total ? "已完成" : t.measured == total ? "待复测" : t.key ? "已暂停" : "待机");
    start->setText(!idle ? "暂停采集" : t.good == total ? "全部测点有效" :
        t.measured == total ? "补扫异常点" : t.key ? "继续扫查" : "开始扫查");
    start->setEnabled(session.state() != Session::Pausing && (!idle || t.good != total));
    progress->setText(QString("已测 %1 / %2    有效 %3    待复测 %4")
        .arg(t.measured).arg(total).arg(t.good).arg(t.measured-t.good));
    bar->setRange(0, total);
    bar->setValue(t.measured);
    if (offline || loading) {
        state->setText(loading ? "加载中" : "重算中");
        start->setText(loading ? "取消加载" : "离线分析中");
        start->setEnabled(loading);
        info->setText(loading ? "正在校验原始波形…" : "正在离线重算，在线结果保持不变");
    } else if (!idle) info->setText(QString("本机 TCP   ·   %1   ·   %2 点 × %3 帧   ·   100 MS/s")
        .arg(t.reference ? "基准已采集" : "等待基准").arg(t.spec.length).arg(t.spec.repeats));
    select(latest >= 0 ? latest : selected);
}

void Window::select(int id)
{
    const auto &t = session.task();
    selected = id >= 0 && id < t.grid.size() ? id : -1;
    map->selected = selected;
    map->update();
    profile->selected = selected;
    profile->update();
    const QSignalBlocker guard(attempt);
    attempt->clear();
    if (selected >= 0) {
        const int count = int(t.points[selected].size());
        for (int i = 1; i <= count; ++i) attempt->addItem(QString("第 %1 次").arg(i));
        attempt->setCurrentIndex(count-1);
    }
    attempt->setEnabled(attempt->count() > 1);
    retry->setEnabled(session.state() == Session::Idle && attempt->count() > 0);
    showResult();
}

void Window::showResult()
{
    const auto &t = session.task();
    const bool reset = trace->ref.has_value() != t.reference.has_value() ||
        (t.reference && trace->ref && t.reference->size() != trace->ref->size());
    trace->ref = t.reference;
    if (reset) trace->resetRange();
    trace->wave.reset();
    point->setText(selected < 0 ? "点击分布图查看测点" :
        QString("P%1     X %2 mm    Y %3 mm").arg(selected+1).arg(t.grid.x(selected)).arg(t.grid.y(selected)));
    delay->setText("—  ns");
    quality->setText("未采集");
    if (selected >= 0 && attempt->currentIndex() >= 0) {
        const auto &reading = t.points[selected][attempt->currentIndex()];
        auto raw = session.frame(selected, attempt->currentIndex()+1);
        if (!raw.empty()) trace->wave = std::move(raw);
        const auto &r = reading.result;
        if (r.valid()) {
            delay->setText(QString::number(r.delay, 'f', 2) + " ns");
            quality->setText(QString("相关 %1   ·   模拟 %2 MPa")
                 .arg(r.correlation, 0, 'f', 3).arg(r.delay*demoFactor, 0, 'f', 1));
        } else quality->setText(qualityText(r.quality) + "，建议复测");
        if (t.spec.repeats > 1) {
            const QString sd = reading.accepted > 1
                ? QString("    s = %1 ns").arg(reading.deviation,0,'f',2) : "";
            quality->setText(quality->text() + QString("\n首帧预览 · 有效 %1/%2")
                .arg(reading.accepted).arg(t.spec.repeats) + sd);
        }
    }
    trace->update();
}

void Window::browse()
{
    const auto items = session.tasks();
    if (items.empty()) { info->setText("暂无历史记录"); return; }
    QStringList names;
    for (const auto &[key, title] : items) names << QString("#%1    %2").arg(key).arg(title);
    const auto choice = QInputDialog::getItem(this, "历史记录", "任务编号 / 创建时间 / 工件", names, 0, false);
    if (choice.isEmpty()) return;
    const int index = names.indexOf(choice);
    if (index >= 0) session.loadAsync(items[index].first);
}

void Window::loaded(bool ok)
{
    if (!ok) {
        info->setText("读取已取消或波形校验失败，保留当前任务");
        return;
    }
    const auto &t = session.task();
    select(-1);
    name->setText(t.name);
    step->setCurrentIndex(step->findData(t.grid.step));
    for (int i = 0; i < sampling->count(); ++i) {
        const auto cfg = sampling->itemData(i).value<Spec>();
        if (cfg.length == t.spec.length && cfg.repeats == t.spec.repeats &&
            cfg.interference == t.spec.interference) sampling->setCurrentIndex(i);
    }
    for (int id = 0; id < t.grid.size(); ++id)
        if (!t.points[id].empty()) { select(id); break; }
    info->setText(t.legacy ? "旧版任务，按原始波形与默认参数重算   ·   点击查看历次记录" :
                            "历史记录已校验   ·   可打开离线分析对比参数");
}

void Window::exportFile(bool pdf)
{
    const auto &t = session.task();
    const QString path = QFileDialog::getSaveFileName(this, "导出仿真记录",
        QString("PlateScan-%1.").arg(t.key) + (pdf ? "pdf" : "csv"),
        pdf ? "PDF (*.pdf)" : "CSV (*.csv)");
    if (path.isEmpty()) return;
    const QString error = writeReport(session, path, pdf, mode->currentIndex());
    if (!error.isEmpty()) QMessageBox::warning(this, "导出失败", error);
    else {
        info->setText("已导出   ·   " + path);
        info->setToolTip(path);
    }
}
