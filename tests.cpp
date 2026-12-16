#include "session.h"
#include "window.h"
#include "plots.h"
#include "report.h"
#include <QApplication>
#include <QPushButton>
#include <QComboBox>
#include <QTemporaryDir>
#include <QtTest>

using namespace scan;

class ScanTests : public QObject {
    Q_OBJECT
private slots:
    void grid()
    {
        for (int step : {5, 10, 20}) {
            Grid grid{step};
            QSet<int> visited;
            int last = 0;
            for (int i = 0; i < grid.size(); ++i) {
                const int id = grid.pointAt(i);
                QVERIFY(id >= 0 && id < grid.size());
                if (i) QCOMPARE(qAbs(grid.x(id)-grid.x(last)) + qAbs(grid.y(id)-grid.y(last)), step);
                visited.insert(id);
                last = id;
            }
            QCOMPARE(visited.size(), grid.size());
        }
    }

    void timing()
    {
        const auto ref = pulse(0, 42);
        for (double lag : {-8., -2.25, 0., 4.5, 9.}) {
            const auto result = analyze(ref, pulse(lag, 10));
            QVERIFY(result.valid());
            QVERIFY(std::abs(result.delay - lag*sampleNs) < 0.5);
        }
        QCOMPARE(analyze(ref, Wave{}).quality, Quality::Weak);
        QCOMPARE(analyze(ref, pulse(0, 1, 50000)).quality, Quality::Clipped);
        QVERIFY(!analyze(ref, pulse(14, 42)).valid());
    }

    void fullScan()
    {
        Task task;
        task.reference = pulse(0, 42);
        for (int i = 0; i < task.grid.size(); ++i) {
            const int id = task.grid.pointAt(i);
            const auto wave = simulate(task.grid.x(id), task.grid.y(id), 1);
            task.append(id, {wave, analyze(*task.reference, wave)});
        }
        QCOMPARE(task.measured, 651);
        QCOMPARE(task.good, 648);
    }

    void pendingCommit()
    {
        QTemporaryDir dir;
        const auto file = dir.filePath("pending.sqlite");
        qint64 key = 0;
        {
            Session s;
            QVERIFY(s.open(file).isEmpty());
            // 在主线程尚未处理回执时断线，不能立即允许新任务覆盖当前任务。
            connect(&s, &Session::frameQueued, &s, [&](int id) {
                if (id != 0) return;
                s.breakLink();
                QCOMPARE(s.state(), Session::Pausing);
                QCOMPARE(s.task().measured, 0);
                s.reset(20);
                QCOMPARE(s.task().grid.step, 10);
            });
            s.start("在途提交");
            key = s.task().key;
            QTRY_COMPARE_WITH_TIMEOUT(s.state(), Session::Idle, 7000);
            QCOMPARE(s.task().measured, 1);

            // 第二帧投递后直接退出局部事件循环，模拟关闭窗口时不再处理 GUI 回执。
            QEventLoop loop;
            connect(&s, &Session::frameQueued, &loop, [&](int id) {
                if (id == 1) loop.quit();
            });
            QTimer::singleShot(7000, &loop, [&] { loop.exit(1); });
            s.start({});
            QCOMPARE(loop.exec(), 0);
        }
        Session reopened;
        QVERIFY(reopened.open(file).isEmpty());
        QVERIFY(reopened.load(key));
        QCOMPARE(reopened.task().measured, 2);
        QCOMPARE(reopened.task().points[1].size(), 1u);
    }

    void recovery()
    {
        QTemporaryDir dir;
        const auto file = dir.filePath("test.sqlite");
        qint64 key;
        int count;
        {
            Session s;
            QVERIFY(s.open(file).isEmpty());
            s.reset(20);
            s.start("板材 A");
            QTRY_VERIFY_WITH_TIMEOUT(s.task().measured >= 3, 7000);
            s.pause();
            QTRY_COMPARE(s.state(), Session::Idle);
            s.start({});
            s.breakLink();
            count = s.task().measured;
            key = s.task().key;
            QVERIFY(count >= 3 && count < 176);
        }
        Session s;
        QVERIFY(s.open(file).isEmpty());
        QVERIFY(s.load(key));
        QCOMPARE(s.task().measured, count);
        s.start({});
        QTRY_COMPARE_WITH_TIMEOUT(s.state(), Session::Idle, 30000);
        QCOMPARE(s.task().measured, 176);
        QCOMPARE(s.task().good, 173);
        s.start({});
        QTRY_COMPARE(s.state(), Session::Idle);
        QCOMPARE(s.task().good, 176);
        QVERIFY(s.load(key));
        int total = 0;
        for (const auto &history : s.task().points) total += int(history.size());
        QCOMPARE(total, 179);
        QCOMPARE(s.task().good, 176);
    }

    void workstation()
    {
        // 实际运行窗口和本机 TCP 子进程，不读写用户的检测数据库。
        Session s;
        QVERIFY(s.open(":memory:").isEmpty());
        Window window(s);
        // Windows 的 offscreen 插件没有系统字体。沿用桌面字体引擎但不显示测试窗口。
        window.setAttribute(Qt::WA_DontShowOnScreen);
        window.resize(1180, 800);
        window.show();
        QVERIFY(QFontMetrics(window.font()).inFont(QChar(u'测')));
        const QString dir = QDir::currentPath() + "/test-output/";
        QVERIFY(QDir().mkpath(dir));
        window.resize(960, 630);
        QVERIFY(window.grab().save(dir+"ready.png"));
        window.resize(1180, 800);
        auto *start = window.findChild<QPushButton *>("primary");
        auto *link = window.findChild<QPushButton *>("disconnect");
        auto *retry = window.findChild<QPushButton *>("repeatPoint");
        auto *attempt = window.findChild<QComboBox *>("attempt");
        auto *map = window.findChild<PlateMap *>();
        QVERIFY(start && link && retry && attempt && map);
        start->click();
        QTRY_VERIFY_WITH_TIMEOUT(s.task().measured >= 4, 7000);
        link->click();
        QTRY_COMPARE(s.state(), Session::Idle);
        QVERIFY(!s.connected());
        start->click();
        QTRY_COMPARE_WITH_TIMEOUT(s.state(), Session::Idle, 60000);
        QCOMPARE(s.task().good, 648);
        QCOMPARE(start->text(), "补扫异常点");
        QVERIFY(writeReport(s, dir+"stage.pdf", true, 0).isEmpty());
        start->click();
        QTRY_COMPARE(s.state(), Session::Idle);
        QCOMPARE(s.task().good, 651);
        QVERIFY(writeReport(s, dir+"complete.pdf", true, 1).isEmpty());
        QVERIFY(writeReport(s, dir+"samples.csv", false, 0).isEmpty());
        QFile csv(dir+"samples.csv");
        QVERIFY(csv.open(QIODevice::ReadOnly));
        const auto rows = csv.readAll().split('\n');
        QCOMPARE(rows.size(), 656); // 表头、654 次尝试、结尾换行
        QCOMPARE(rows.at(1).split(',').size(), 10);
        QVERIFY(rows.at(131).contains("信号过弱"));
        QVERIFY(rows.at(132).contains("有效"));
        QVERIFY(s.load(s.task().key));
        // 选中第一处弱信号，核对补扫前后的波形都能调出。
        QTest::mouseClick(map, Qt::LeftButton, Qt::NoModifier,
            QPoint(54+(map->width()-160)*6.5/31, map->height()-34-(map->height()-47)*4.5/21));
        QCOMPARE(map->selected, 130);
        QCOMPARE(attempt->count(), 2);
        attempt->setCurrentIndex(0);
        QCOMPARE(attempt->currentIndex(), 0);
        attempt->setCurrentIndex(1);
        QVERIFY(window.grab().save(dir+"workstation.png"));
        retry->click();
        QTRY_COMPARE(s.state(), Session::Idle);
        QCOMPARE(attempt->count(), 3);
        QCOMPARE(s.task().good, 651);
    }
};

int main(int argc, char **argv)
{
    if (argc == 3 && QByteArrayView(argv[1]) == "--device") {
        QCoreApplication app(argc, argv);
        return runSimulator(app.arguments().last().toUShort());
    }
    QApplication app(argc, argv);
    app.setStyle("Fusion");
    app.setFont(QFont("Microsoft YaHei UI", 10));
    ScanTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "tests.moc"
