#include "session.h"
#include "window.h"
#include "plots.h"
#include "report.h"
#include "analysisdialog.h"
#include "batch.h"
#include "parallel.h"
#include <QCheckBox>
#include <QDataStream>
#include <QSqlQuery>
#include <QSqlError>
#include <QTableWidget>
#include <QTabWidget>
#include <QElapsedTimer>
#include <QtEndian>
#include <complex>
#include <numbers>
#include <QApplication>
#include <QPushButton>
#include <QComboBox>
#include <QTemporaryDir>
#include <QtTest>

using namespace scan;

class ScanTests : public QObject {
    Q_OBJECT
private slots:
    void signalChecks()
    {
        const auto ref = pulse(0,42,12000,4096);
        auto s = Settings::defaults(4096);
        for (double lag : {-96., -2.25, 0., 4.5, 110.}) {
            const auto r = analyze(ref,pulse(lag,20,12000,4096),s);
            QVERIFY(r.valid());
            QVERIFY(std::abs(r.delay-lag*sampleNs) < .5);
        }
        auto bad = s;
        bad.begin = INT_MAX;
        QVERIFY(!analyze(ref,ref,bad).valid());
        bad = s;
        bad.radius = 0;
        QVERIFY(!analyze(ref,ref,bad).valid());
        QVERIFY(!analyze(ref,Wave(512),s).valid());
        QVERIFY(!analyze({}, {}, s).valid());
        QVERIFY(filter(ref,50).empty());
        const auto clean = simulate(0,0,1,{4096});
        const auto noisy = simulate(0,0,1,{4096,1,true});
        const auto ideal = analyze(ref,clean,s);
        QVERIFY(ideal.valid());
        QVERIFY(!analyze(ref,noisy,s).valid());
        s.cutoff = 16;
        const auto restored = analyze(ref,noisy,s);
        QVERIFY(restored.valid());
        QVERIFY(std::abs(restored.delay-ideal.delay) < .5);
        auto clipped = noisy;
        clipped[0] = -32768;
        QCOMPARE(analyze(ref,clipped,s).quality,Quality::Clipped);
        auto drift = clean;
        for (int i = 0; i < 4096; ++i) drift[i] += int(120*std::sin(i*.002));
        QVERIFY(std::abs(analyze(ref,drift,s).delay-ideal.delay) < .5);
        Wave echo(4096);
        for (int i = 48; i < 4048; ++i) echo[i] = (ref[i-48]+ref[i+48])/2;
        QVERIFY(!analyze(ref,echo,s).valid());
        Wave group;
        for (int i = 0; i < 4; ++i) group.insert(group.end(),clean.begin(),clean.end());
        std::fill_n(group.begin(),4096,0);
        auto result = evaluate(ref,group,{4096,4},s);
        QCOMPARE(result.accepted,3);
        QVERIFY(result.result.valid());
        QCOMPARE(result.deviation,0.);
        std::fill_n(group.begin(),8192,0);
        QVERIFY(!evaluate(ref,group,{4096,4},s).result.valid());
    }

    void frequency()
    {
        // 与直接定义的 DFT 比较，包含直流和奈奎斯特两端。
        constexpr double tau = 2*std::numbers::pi;
        Series input(64);
        for (int i = 0; i < 64; ++i) input[i] = 80 + 33*std::cos(tau*7*i/64);
        const auto bins = spectrum(input);
        QCOMPARE(bins.size(),33u);
        QCOMPARE(std::max_element(bins.begin(),bins.end())-bins.begin(),7);
        for (int k = 0; k <= 32; ++k) {
            std::complex<double> sum{};
            for (int j = 0; j < 64; ++j)
                sum += (input[j]-80)*(.5-.5*std::cos(tau*j/63))*std::polar(1.,-tau*k*j/64);
            const double expected = std::abs(sum)*(k && k < 32 ? 2 : 1)/31.5;
            QVERIFY(std::abs(expected-bins[k]) < 1e-9);
        }
        QVERIFY(spectrum(Series(15)).empty());
    }

    void interpolation()
    {
        Grid g;
        Series z(g.size(),25.);
        QCOMPARE(interpolate(g,z,4.5,7.5,true),25.);
        for (int id = 0; id < g.size(); ++id) z[id] = 2.*(id%g.cols())-id/g.cols();
        QCOMPARE(interpolate(g,z,4.25,7.5,false),1.);
        QCOMPARE(interpolate(g,z,30,20,false),40.);
        QVERIFY(std::isnan(interpolate(g,z,31,20,true)));
        z[1] = NAN;
        for (bool idw : {false,true}) {
            QVERIFY(std::isnan(interpolate(g,z,.5,.5,idw)));
            QCOMPARE(interpolate(g,z,0,0,idw),0.);
        }
    }

    void spatial()
    {
        Grid g;
        Series z(g.size());
        for (int i = 0; i < g.size(); ++i) z[i] = 3*g.x(i)-4*g.y(i);
        for (auto [mode,expected] : {std::pair{Quantity::Dx,3.}, {Quantity::Dy,-4.},
                                      {Quantity::Magnitude,5.}})
            for (double v : gradient(g,z,mode)) QCOMPARE(v,expected);
        for (auto l : contours(g,z,10)) {
            QVERIFY(std::abs((3*l.x1-4*l.y1)*g.step-10) < 1e-10);
            QVERIFY(std::abs((3*l.x2-4*l.y2)*g.step-10) < 1e-10);
        }
        std::atomic_bool cancel{false};
        z[1] = NAN;
        QVERIFY(std::isnan(gradient(g,z,Quantity::Dx)[2]));
        QCOMPARE(gradient(g,z,Quantity::Dy)[2],-4.);
        for (bool idw : {false,true}) {
            const auto a = reconstruct(g,z,idw,2,1,cancel);
            const auto b = reconstruct(g,z,idw,2,4,cancel);
            QCOMPARE(a.values.size(),size_t(601*401));
            QCOMPARE(a.values.size(),b.values.size());
            QVERIFY(std::isnan(a.values[10]));
            QCOMPARE(a.values.back(),100.f);
            QVERIFY(std::equal(a.values.begin(),a.values.end(),b.values.begin(),[](float x,float y) {
                return x == y || (std::isnan(x) && std::isnan(y));
            }));
        }
        Series saddle(g.size(),NAN);
        saddle[0] = saddle[g.cols()+1] = 2;
        saddle[1] = saddle[g.cols()] = -1;
        QCOMPARE(contours(g,saddle,0).size(),2u);
        saddle[0] = NAN;
        QVERIFY(contours(g,saddle,0).empty());
        QVERIFY(!parallelFor(100,4,cancel,[](int){ throw std::bad_alloc(); }));
        QVERIFY(parallelFor(100,4,cancel,[](int){}));
        cancel = true;
        QVERIFY(reconstruct(g,z,false,16,8,cancel).values.empty());
    }

    void spectral()
    {
        Wave wave(4096*4);
        for (size_t i = 0; i < wave.size(); ++i)
            wave[i] = int16_t(10000*std::sin(2*std::numbers::pi*.32*i));
        const Spec spec{4096,4};
        const auto f = features(wave,spec);
        QVERIFY(std::abs(f.peak-32) < .013);
        QVERIFY(std::abs(f.centroid-32) < .001);
        QVERIFY(f.band > 99.9 && f.band <= 100);
        QVERIFY(!features(Wave(512),{}).available());
        QVERIFY(!features(wave,{}).available());
        const Reference ref(pulse(0,42,12000,4096),Settings::defaults(4096));
        wave.clear();
        for (int j = 0; j < spec.repeats; ++j) {
            auto w = simulate(20,50,1,spec,j);
            wave.insert(wave.end(),w.begin(),w.end());
        }
        const auto serial = ref.measure(wave,spec);
        const auto concurrent = ref.measure(wave,spec,4);
        QVERIFY(serial.result.valid());
        QCOMPARE(serial.result.delay,concurrent.result.delay);
        QCOMPARE(serial.deviation,concurrent.deviation);
        std::atomic_bool cancel{false};
        const std::vector<Wave> batch(4,wave);
        auto results = computeBatch(ref,batch,spec,4,cancel,true);
        QCOMPARE(results.size(),4u);
        for (const auto &r : results) {
            QCOMPARE(r.result.delay,serial.result.delay);
            QCOMPARE(r.frequency.band,features(wave,spec).band);
        }
    }

    void protocol()
    {
        auto h = requestHeader(10,0,0,0,1,{4096,4},1);
        QByteArray data = h + QByteArray(8192,0);
        const auto crc = qChecksum(data);
        data.resize(data.size()+2);
        qToBigEndian(crc,data.data()+data.size()-2);
        Wave result;
        QVERIFY(decodeFrame(data,h,result));
        QCOMPARE(result.size(),4096u);
        QVERIFY(!decodeFrame(data.chopped(1),h,result));
        QVERIFY(!decodeFrame(data+data,h,result));
        QVERIFY(!decodeFrame(data,requestHeader(11,0,0,0,1,{4096,4},2),result));
        data[50] = 1;
        QVERIFY(!decodeFrame(data,h,result));
        QVERIFY(!decodeFrame(data,{},result));
    }

    void parallel()
    {
        std::atomic_bool cancel{false};
        const auto reference = pulse(0,42);
        std::vector<Wave> inputs;
        for (int x = 0; x <= 300; x+=5) inputs.push_back(simulate(x,40,1));
        const auto single = computeBatch(reference,inputs,{},{},1,cancel);
        QCOMPARE(single.size(),inputs.size());
        for (int threads : {2,4}) {
            const auto results = computeBatch(reference,inputs,{},{},threads,cancel);
            QCOMPARE(results.size(),single.size());
            for (size_t i = 0; i < single.size(); ++i) {
                QCOMPARE(single[i].result.quality,results[i].result.quality);
                QCOMPARE(single[i].result.delay,results[i].result.delay);
                QCOMPARE(single[i].result.correlation,results[i].result.correlation);
            }
        }
    }

    void legacy()
    {
        QTemporaryDir dir;
        const auto old = dir.filePath("scans-v1.sqlite"), path = dir.filePath("scans-v2.sqlite");
        {
            auto db = QSqlDatabase::addDatabase("QSQLITE","fixture");
            db.setDatabaseName(old);
            QVERIFY(db.open());
            QSqlQuery q(db);
            QVERIFY(q.exec("CREATE TABLE tasks(id INTEGER PRIMARY KEY,name TEXT,step INTEGER,created TEXT)"));
            QVERIFY(q.exec("INSERT INTO tasks VALUES(1,'历史任务',10,'2026-01-01')"));
            QVERIFY(q.exec("CREATE TABLE samples(task INTEGER,point INTEGER,attempt INTEGER,wave BLOB,"
                           "crc INTEGER,PRIMARY KEY(task,point,attempt))"));
            for (int i : {-1,0}) {
                const auto w = pulse(i+1,42);
                QByteArray bytes(1024,0);
                qToLittleEndian<qint16>(w.data(),w.size(),bytes.data());
                q.prepare("INSERT INTO samples VALUES(1,?,1,?,?)");
                q.addBindValue(i);
                q.addBindValue(bytes);
                q.addBindValue(int(qChecksum(bytes)));
                QVERIFY(q.exec());
            }
        }
        QSqlDatabase::removeDatabase("fixture");
        QFile file(old);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto original = file.readAll();
        file.close();
        Session s;
        const auto error = s.open(path);
        QVERIFY2(error.isEmpty(),qPrintable(error));
        QVERIFY(s.load(1));
        QVERIFY(s.task().legacy);
        QCOMPARE(s.task().good,1);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(),original);
        file.close();
        s.start({},0);
        QTRY_COMPARE(s.state(),Session::Idle);
        QCOMPARE(s.task().points[0].size(),2u);
        {
            auto db = QSqlDatabase::addDatabase("QSQLITE","damage");
            db.setDatabaseName(path);
            QVERIFY(db.open());
            QSqlQuery q(db);
            // 按 1.1 的流布局写一个不含 FFT 的分析版本，验证旧数据不会伪造零值。
            QByteArray payload;
            QDataStream out(&payload,QIODevice::WriteOnly);
            out.setVersion(QDataStream::Qt_6_5);
            out << quint32(0x01010001) << 160 << 176 << 14 << .9 << 0. << 1 << 1
                << 0 << 1 << 0 << 10. << .99 << 1 << 0.;
            q.prepare("INSERT INTO analyses(task,created,data,crc) VALUES(1,'old',?,?)");
            q.addBindValue(payload);
            q.addBindValue(int(qChecksum(payload)));
            QVERIFY(q.exec());
            QVERIFY(s.viewVersion(q.lastInsertId().toLongLong()));
            QVERIFY(!s.analysis().hasSpectrum);
            QVERIFY(!s.analysis().rows[0].revised.frequency.available());
            QVERIFY(q.exec("UPDATE samples SET crc=crc+1 WHERE point=0"));
            QVERIFY(q.exec("CREATE TRIGGER no_write BEFORE INSERT ON samples BEGIN SELECT RAISE(FAIL,'disk'); END"));
        }
        QSqlDatabase::removeDatabase("damage");
        QVERIFY(!s.load(1));
        s.start({},0);
        QTRY_COMPARE(s.state(),Session::Idle);
        QCOMPARE(s.task().points[0].size(),2u);
        QCOMPARE(s.task().measured,1);
    }

    void enhanced()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath("enhanced.sqlite");
        const Spec spec{4096,8,true};
        qint64 key, version;
        auto settings = Settings::defaults(4096);
        settings.cutoff = 16;
        {
            Session s;
            QVERIFY(s.open(path).isEmpty());
            s.reset(20,spec);
            s.start("增强任务");
            key = s.task().key;
            QTRY_VERIFY_WITH_TIMEOUT(s.task().measured >= 6,15000);
            s.breakLink();
            QTRY_COMPARE(s.state(),Session::Idle);
            QVERIFY(s.load(key));
            QCOMPARE(s.frame(0,1,7).size(),4096u);
            QVERIFY(s.frame(0,1,8).empty());
            QCOMPARE(s.task().points[0].back().accepted,0);
            QSignalSpy done(&s,&Session::analyzed);
            QVERIFY(s.reanalyze(settings,4));
            QVERIFY(!s.reanalyze(settings,4));
            QTRY_COMPARE_WITH_TIMEOUT(done.size(),1,15000);
            QVERIFY2(done.front()[0].toString().isEmpty(),qPrintable(done.front()[0].toString()));
            version = s.analysis().key;
            QVERIFY(version > 0);
            QCOMPARE(s.analysis().rows[0].revised.accepted,8);
            QVERIFY(s.analysis().rows[0].revised.deviation > 0);
            for (int i = 0; i < 20; ++i) {
                QVERIFY(s.reanalyze(settings,2));
                s.cancel();
                QTRY_COMPARE(s.state(),Session::Idle);
                QCOMPARE(s.analysis().key,version);
            }
            QCOMPARE(s.versions().size(),1);
            s.start({},0);
            QTRY_COMPARE_WITH_TIMEOUT(s.state(),Session::Idle,10000);
            QCOMPARE(s.task().points[0].size(),2u);
        }
        Session s;
        QVERIFY(s.open(path).isEmpty());
        s.loadAsync(key);
        QTRY_COMPARE(s.state(),Session::Idle);
        QCOMPARE(s.task().spec.repeats,8);
        QVERIFY(s.viewVersion(version));
        QCOMPARE(s.analysis().rows[0].attempt,1);
        QCOMPARE(s.analysis().settings.cutoff,16.);
        QVERIFY(s.analysis().hasSpectrum);
        const auto &freq = s.analysis().rows[0].revised.frequency;
        QVERIFY(freq.available() && freq.band > 0);
        Wave input;
        for (int j = 0; j < 8; ++j) {
            auto frame = s.frame(0,1,j);
            input.insert(input.end(),frame.begin(),frame.end());
        }
        QCOMPARE(freq.band,features(input,spec).band);
        const auto dest = QDir::currentPath()+"/test-output/";
        QVERIFY(QDir().mkpath(dest));
        QVERIFY(writeComparison(s,dest+"analysis.csv").isEmpty());
        AnalysisDialog dialog(s,0,nullptr);
        dialog.setAttribute(Qt::WA_DontShowOnScreen);
        dialog.show();
        QVERIFY(dialog.grab().save(dest+"preview.png"));
        const auto button = dialog.findChild<QPushButton *>("primary");
        QVERIFY(button);
        button->click();
        QTRY_COMPARE_WITH_TIMEOUT(s.state(),Session::Idle,15000);
        QVERIFY(s.analysis().key != version);
        QCOMPARE(s.analysis().rows[0].attempt,2);
        QVERIFY(dialog.grab().save(dest+"versions.png"));
        auto *resolution = dialog.findChild<QComboBox *>("resolution");
        auto *method = dialog.findChild<QComboBox *>("interpolation");
        auto *map = dialog.findChild<PlateMap *>();
        QVERIFY(resolution && method && map);
        resolution->setCurrentIndex(3);
        method->setCurrentIndex(1);
        resolution->setCurrentIndex(0);
        QTRY_COMPARE_WITH_TIMEOUT(map->imageSize(),QSize(601,401),10000);
        method->setCurrentIndex(0);
        QVERIFY(map->imageSize().isEmpty());
        resolution->setCurrentIndex(3);
        method->setCurrentIndex(2); // 关闭窗口时取消尚在执行的重建
        QVERIFY(s.reanalyze(settings,1)); // 析构时取消在途作业
    }

    // 完整 5208 帧端到端验收耗时较长，单独调用 scan_tests longRun 并设置环境变量启用。
    void longRun()
    {
        if (!qEnvironmentVariableIsSet("PLATESCAN_LONG_TEST")) return;
        QTemporaryDir dir;
        const QString path = dir.filePath("long.sqlite");
        const auto dest = QDir::currentPath()+"/test-output/";
        QVERIFY(QDir().mkpath(dest));
        Session s;
        QVERIFY(s.open(path).isEmpty());
        Window window(s);
        window.setAttribute(Qt::WA_DontShowOnScreen);
        window.resize(1180,840);
        window.show();
        s.reset(10,{4096,8,true});
        QElapsedTimer clock;
        clock.start();
        QList<qint64> gaps;
        qint64 previous = 0;
        QTimer timer;
        timer.setTimerType(Qt::PreciseTimer);
        connect(&timer,&QTimer::timeout,this,[&] {
            const auto now = clock.elapsed();
            gaps.append(now-previous);
            previous = now;
        });
        timer.start(20);
        s.start("长帧干扰测试");
        QTRY_COMPARE_WITH_TIMEOUT(s.state(),Session::Idle,300000);
        QCOMPARE(s.task().measured,651);
        const auto elapsed = clock.elapsed();
        s.loadAsync(s.task().key);
        QTRY_COMPARE_WITH_TIMEOUT(s.state(),Session::Idle,15000);
        QCOMPARE(s.task().measured,651);
        auto p = Settings::defaults(4096);
        p.cutoff = 16;
        QSignalSpy finished(&s,&Session::analyzed);
        QVERIFY(s.reanalyze(p,4));
        QTest::qWait(60);
        const auto stop = clock.elapsed();
        s.cancel();
        QTRY_COMPARE_WITH_TIMEOUT(s.state(),Session::Idle,5000);
        QCOMPARE(s.versions().size(),0);
        const auto retry = clock.elapsed();
        QVERIFY(s.reanalyze(p,4));
        QTRY_COMPARE_WITH_TIMEOUT(s.state(),Session::Idle,90000);
        timer.stop();
        QCOMPARE(finished.size(),2);
        const auto &job = s.analysis();
        QCOMPARE(job.rows.size(),651u);
        int valid = 0, frames = 0;
        for (auto &row : job.rows) {
            valid += row.revised.result.valid();
            frames += row.revised.accepted;
        }
        QCOMPARE(valid,648);
        QCOMPARE(frames,5184);
        std::sort(gaps.begin(),gaps.end());
        QVERIFY(!gaps.isEmpty());
        qInfo() << "TCP ms" << elapsed << "original" << s.task().good << "revised" << valid
                << "cancel ms" << retry-stop << "recompute ms" << clock.elapsed()-retry
                << "timer gap P95 ms" << gaps[gaps.size()*95/100] << "max" << gaps.last();
        QVERIFY(writeComparison(s,dest+"full.csv").isEmpty());
        AnalysisDialog dlg(s,0,nullptr);
        dlg.setAttribute(Qt::WA_DontShowOnScreen);
        dlg.show();
        QVERIFY(dlg.grab().save(dest+"full-preview.png"));
        dlg.findChild<QTabWidget *>()->setCurrentIndex(1);
        QVERIFY(dlg.grab().save(dest+"full-results.png"));
        dlg.findChild<QTabWidget *>()->setCurrentIndex(2);
        QVERIFY(dlg.grab().save(dest+"full-map.png"));
        auto *quantity = dlg.findChild<QComboBox *>("quantity");
        auto *resolution = dlg.findChild<QComboBox *>("resolution");
        auto *method = dlg.findChild<QComboBox *>("interpolation");
        auto *map = dlg.findChild<PlateMap *>();
        auto *lines = dlg.findChild<QCheckBox *>();
        QVERIFY(quantity && resolution && method && map && lines);
        quantity->setCurrentIndex(4);
        resolution->setCurrentIndex(3);
        method->setCurrentIndex(1);
        lines->setChecked(true);
        QTRY_COMPARE_WITH_TIMEOUT(map->imageSize(),QSize(4801,3201),30000);
        QVERIFY(dlg.grab().save(dest+"stress.png"));
        resolution->setCurrentIndex(1);
        quantity->setCurrentIndex(7);
        QTRY_COMPARE_WITH_TIMEOUT(map->imageSize(),QSize(1201,801),15000);
        QVERIFY(dlg.grab().save(dest+"gradient.png"));
        method->setCurrentIndex(0);
        quantity->setCurrentIndex(10);
        QVERIFY(dlg.grab().save(dest+"band.png"));
    }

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
        QCOMPARE(analyze(ref, Wave(512)).quality, Quality::Weak);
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
            task.append(id, evaluate(*task.reference, wave, {}, {}));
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
