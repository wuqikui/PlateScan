#include "report.h"
#include "plots.h"
#include <QDateTime>
#include <QPainter>
#include <QPdfWriter>
#include <QSaveFile>
#include <QTextStream>

QString qualityText(scan::Quality q)
{
    using scan::Quality;
    switch (q) {
    case Quality::Good: return "有效";
    case Quality::Weak: return "信号过弱";
    case Quality::Clipped: return "幅值削顶";
    case Quality::Uncertain: return "相关峰不可靠";
    }
    return {};
}

namespace {
bool writeCsv(const scan::Task &task, QIODevice &file)
{
    QTextStream out(&file);
    out.setGenerateByteOrderMark(true);
    out << "任务号,工件编号,测点,X_mm,Y_mm,次数,状态,声时差_ns,模拟应力_MPa,相关系数\r\n";
    // 保留每次尝试而非只导出最终结果。引号转义并防止表格软件解释公式。
    QString name = task.name;
    name.replace('"', "\"\"");
    if (!name.isEmpty() && QString("=+-@").contains(name.front())) name.prepend(QChar(39));
    for (int id = 0; id < task.grid.size(); ++id) {
        int index = 0;
        for (const auto &reading : task.points[id]) {
            const auto &r = reading.result;
            out << task.key << ",\"" << name << "\"," << id+1 << ',' << task.grid.x(id) << ','
                << task.grid.y(id) << ',' << ++index << ',' << qualityText(r.quality) << ',';
            if (r.valid()) out << r.delay << ',' << r.delay*scan::demoFactor << ',' << r.correlation;
            else out << ",,";
            out << "\r\n";
        }
    }
    out.flush();
    return out.status() == QTextStream::Ok;
}

bool writePdf(const scan::Session &session, QIODevice &file, int mode)
{
    const auto &t = session.task();
    QPdfWriter writer(&file);
    writer.setPageSize(QPageSize(QPageSize::A4));
    writer.setResolution(120);
    QPainter p(&writer);
    if (!p.isActive()) return false;
    // 使用独立的逻辑画布，报告不受主窗口宽高、选中框和显示器缩放影响。
    p.setWindow(0, 0, 900, 1300);
    auto text = [&](int x, int y, const QString &line, int size = 19, bool bold = false) {
        QFont font("Microsoft YaHei UI");
        font.setPixelSize(size);
        font.setBold(bold);
        p.setFont(font);
        p.drawText(x, y, line);
    };
    p.fillRect(0, 0, 900, 94, QColor("#10253e"));
    p.setPen(Qt::white);
    text(26, 58, "PlateScan    板材超声扫查摘要", 30, true);
    const auto &g = t.grid;
    text(726, 55, t.good == g.size() ? "仿真  /  完成" : "仿真  /  阶段报告");
    p.setPen(QColor("#203b56"));
    text(26, 145, QString("任务 #%1     工件编号").arg(t.key), 18, true);
    p.drawText(QRect(240, 126, 635, 57), Qt::TextWrapAnywhere, t.name);
    text(26, 207, QString("区域  300 × 200 mm      步距  %1 mm      已测  %2 / %3      有效  %4      待复测  %5")
        .arg(g.step).arg(t.measured).arg(g.size()).arg(t.good).arg(t.measured-t.good));
    const QStringList titles{"声时差分布", "模拟应力分布", "信号质量分布"};
    text(26, 271, titles.at(mode), 23, true);
    text(367, 270, "坐标单位 mm     灰色未测     黄斜线待复测", 17);
    PlateMap map(t);
    map.mode = scan::Quantity(mode);
    map.resize(900, 540);
    p.drawPixmap(QRect(0, 305, 900, 540), map.grab());

    text(26, 910, "待复测位置", 22, true);
    QStringList issues;
    for (int i = 0; i < g.size() && issues.size() < 4; ++i) {
        const auto &history = t.points[i];
        if (history.empty() || history.back().result.valid()) continue;
        issues << QString("P%1      X %2 mm    Y %3 mm       %4").arg(i+1)
            .arg(g.x(i)).arg(g.y(i)).arg(qualityText(history.back().result.quality));
    }
    if (issues.empty()) issues << "当前已测点均有效";
    for (int i = 0; i < issues.size(); ++i) text(26, 952 + 35*i, issues[i]);
    if (t.measured-t.good > 4) text(26, 1092, "其余测点请查看 CSV 明细");
    p.fillRect(0, 1130, 900, 158, QColor("#edf3f8"));
    text(26, 1175, "仿真数据，仅供演示。模拟应力 = 声时差 × 1.5 MPa/ns，不能用于工件验收。");
    text(26, 1215, QString("每点按最后一次尝试统计，%1 点 × %2 帧，原始记录见 CSV。")
        .arg(t.spec.length).arg(t.spec.repeats));
    text(26, 1255, "导出时间    " + QDateTime::currentDateTime().toString("yyyy-MM-dd hh:mm:ss"), 17);
    return p.end();
}
} // namespace

QString writeReport(const scan::Session &session, const QString &path, bool pdf, int mode)
{
    if (!session.task().measured || session.state() != scan::Session::Idle ||
        mode < 0 || mode > 2) return "任务或显示模式不可用";
    if (!path.endsWith(pdf ? ".pdf" : ".csv", Qt::CaseInsensitive))
        return "请使用对应的文件扩展名";
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return file.errorString();
    const bool ok = pdf ? writePdf(session, file, mode) : writeCsv(session.task(), file);
    if (!ok) return "生成文件失败，请检查磁盘空间";
    return file.commit() ? QString{} : file.errorString();
}

QString writeComparison(const scan::Session &session, const QString &path)
{
    const auto &job = session.analysis();
    if (!job.key || session.state() != scan::Session::Idle || !path.endsWith(".csv", Qt::CaseInsensitive))
        return "无分析结果或文件扩展名错误";
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return file.errorString();
    QTextStream out(&file);
    out.setGenerateByteOrderMark(true);
    out.setRealNumberPrecision(15);
    const auto &s = job.settings;
    const auto &t = session.task();
    out << "任务,分析版本,时间,算法,帧长,帧数,起点,窗长,半径,相关阈值,FIR_MHz,测点,尝试,"
           "原状态,重算状态,原时差_ns,重算时差_ns,差值_ns,有效帧,标准差_ns,原始主频_MHz,原始谱质心_MHz,原始30至34MHz功率占比_pct\r\n";
    for (const auto &row : job.rows) {
        const auto &a = row.original.result, &b = row.revised.result;
        out << job.task << ',' << job.key << ',' << job.created << (job.hasSpectrum ? ",1.2," : ",1.1,") << t.spec.length << ','
            << t.spec.repeats << ',' << s.begin << ',' << s.width << ',' << s.radius << ','
            << s.threshold << ',' << s.cutoff << ',' << row.point+1 << ',' << row.attempt << ','
            << qualityText(a.quality) << ',' << qualityText(b.quality) << ',';
        if (a.valid()) out << a.delay;
        out << ',';
        if (b.valid()) out << b.delay;
        out << ',';
        if (a.valid() && b.valid()) out << b.delay-a.delay;
        out << ',' << row.revised.accepted << ',';
        if (row.revised.accepted > 1) out << row.revised.deviation;
        const auto &f = row.revised.frequency;
        if (f.available()) out << ',' << f.peak << ',' << f.centroid << ',' << f.band;
        else out << ",,,";
        out << "\r\n";
    }
    out.flush();
    if (out.status() != QTextStream::Ok) return "对比文件写入失败";
    return file.commit() ? QString{} : file.errorString();
}
