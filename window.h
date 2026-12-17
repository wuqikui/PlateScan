#pragma once
#include "session.h"
#include <QMainWindow>

class QLineEdit;
class QComboBox;
class QLabel;
class QPushButton;
class QProgressBar;
class PlateMap;
class Trace;
class Profile;

class Window : public QMainWindow {
public:
    explicit Window(scan::Session &session);
private:
    scan::Session &session;
    PlateMap *map;
    Trace *trace;
    Profile *profile;
    QLineEdit *name;
    QComboBox *step, *attempt, *mode, *sampling, *layer;
    QLabel *state, *progress, *point, *delay, *quality, *info;
    QProgressBar *bar;
    QPushButton *start, *retry, *archive, *fresh, *save, *link, *analyze;
    int selected = -1;
    void refresh(int latest);
    void select(int id);
    void showResult();
    void browse();
    void loaded(bool ok);
    void exportFile(bool pdf);
};
