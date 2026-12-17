#include "window.h"
#include <QApplication>
#include <QDir>
#include <QMessageBox>
#include <QStandardPaths>

int main(int argc, char **argv)
{
    if (argc == 3 && QByteArrayView(argv[1]) == "--device") {
        QCoreApplication app(argc, argv);
        return scan::runSimulator(app.arguments().last().toUShort());
    }
    QApplication app(argc, argv);
    app.setApplicationName("PlateScan");
    app.setApplicationVersion("1.2");
    app.setStyle("Fusion");
    app.setFont(QFont("Microsoft YaHei UI", 10));
    const auto dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    QDir().mkpath(dir);
    scan::Session session;
    const auto error = session.open(dir + "/scans-v2.sqlite");
    if (!error.isEmpty()) {
        QMessageBox::critical(nullptr, "无法打开检测记录", error);
        return 1;
    }
    Window window(session);
    window.show();
    return app.exec();
}
