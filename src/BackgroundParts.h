#pragma once
#include <QSettings>
#include <QStringList>
#include <algorithm>
#include <vector>

// One background part of Settings > Background Part.
struct BackgroundPart {
    QString path;
    bool ownOpacity = false;  // false: uses the shared opacity of all background parts
    int opacity = 40;         // percent (5..100), used when ownOpacity is set
    bool edges = true;        // draw its edge lines (parts made only of lines always show them)
    bool visible = true;      // its own eye in the parts tree (the B key switches all of them on top of this)
    QString group;            // parts with the same group name act as one in the parts tree; empty: in no group
};

// Saved as the QSettings array background/parts (path, ownOpacity, opacity, edges, visible, group). Earlier versions kept only the
// paths: background/paths (0.5-0.8) or the single background/path (0.4); they are read once and replaced by the array.
inline std::vector<BackgroundPart> loadBackgroundParts() {
    QSettings s;
    std::vector<BackgroundPart> parts;
    if (s.contains("background/parts/size")) {  // the array exists (also when it is empty)
        const int n = s.beginReadArray("background/parts");
        for (int i = 0; i < n; ++i) {
            s.setArrayIndex(i);
            BackgroundPart p;
            p.path = s.value("path").toString();
            p.ownOpacity = s.value("ownOpacity", false).toBool();
            p.opacity = std::clamp(s.value("opacity", 40).toInt(), 5, 100);
            p.edges = s.value("edges", true).toBool();
            p.visible = s.value("visible", true).toBool();
            p.group = s.value("group").toString();
            if (!p.path.isEmpty()) parts.push_back(p);
        }
        s.endArray();
        return parts;
    }
    QStringList old = s.value("background/paths").toStringList();
    if (old.isEmpty() && !s.value("background/path").toString().isEmpty()) old << s.value("background/path").toString();
    for (const QString& path : old) {
        BackgroundPart p;
        p.path = path;
        parts.push_back(p);
    }
    return parts;
}

inline void saveBackgroundParts(const std::vector<BackgroundPart>& parts) {
    QSettings s;
    s.remove("background/parts");
    s.beginWriteArray("background/parts", int(parts.size()));
    for (int i = 0; i < int(parts.size()); ++i) {
        s.setArrayIndex(i);
        s.setValue("path", parts[size_t(i)].path);
        s.setValue("ownOpacity", parts[size_t(i)].ownOpacity);
        s.setValue("opacity", parts[size_t(i)].opacity);
        s.setValue("edges", parts[size_t(i)].edges);
        s.setValue("visible", parts[size_t(i)].visible);
        s.setValue("group", parts[size_t(i)].group);
    }
    s.endArray();
    s.remove("background/paths");  // the old forms
    s.remove("background/path");
}

inline QStringList backgroundPartPaths() {
    QStringList paths;
    for (const BackgroundPart& p : loadBackgroundParts()) paths << p.path;
    return paths;
}
