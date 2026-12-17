#pragma once
#include "session.h"
#include <QDialog>
#include <QElapsedTimer>

class QComboBox;
class QCheckBox;
class QSpinBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QProgressBar;
class QTabWidget;
class QTableWidget;
class SignalPreview;
class PlateMap;

class AnalysisDialog final : public QDialog {
public:
    AnalysisDialog(scan::Session &session, int selected, QWidget *parent);
    void reject() override;
private:
    scan::Session &session;
    QComboBox *point, *frame, *filter, *threads, *version;
    QSpinBox *begin, *widthBox, *radius;
    QDoubleSpinBox *threshold;
    QLabel *summary, *status, *details;
    QPushButton *run, *save;
    QProgressBar *progress;
    QTabWidget *tabs;
    QTableWidget *table;
    SignalPreview *chart;
    scan::Task field;
    PlateMap *map;
    QComboBox *mapSource, *method, *resolution;
    QCheckBox *lines;
    QLabel *hint;
    void updateField();
    QWidget *controls;
    QElapsedTimer clock;
    scan::Settings parameters() const;
    void setParameters(scan::Settings s);
    void preview();
    void start();
    void done(const QString &error);
    void showVersion();
    void listVersions();
};
