#pragma once
#include <QSettings>
#include <QStringList>

// The background parts chosen in Settings > Background Part (QSettings background/paths). Versions up to 0.4 had a single
// part in background/path: it becomes the first entry of the list.
inline QStringList backgroundPartPaths() {
    QSettings s;
    if (!s.contains("background/paths") && s.contains("background/path")) {
        const QString old = s.value("background/path").toString();
        s.setValue("background/paths", old.isEmpty() ? QStringList() : QStringList{old});
        s.remove("background/path");
    }
    return s.value("background/paths").toStringList();
}
