#pragma once
#include "session.h"

QString qualityText(scan::Quality quality);
QString writeComparison(const scan::Session &session, const QString &path);

// 空字符串表示成功。把文件写入与文件选择框分开，便于离线验收。
QString writeReport(const scan::Session &session, const QString &path, bool pdf, int mode);
