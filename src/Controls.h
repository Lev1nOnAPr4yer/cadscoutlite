#pragma once
#include <QSettings>
#include <Qt>

enum class Action { Orbit = 0, Pan = 1, Zoom = 2, Roll = 3 };

struct Binding {
    Qt::MouseButton button = Qt::MiddleButton;
    Qt::KeyboardModifier modifier = Qt::NoModifier;
};

// Defaults ("classic" layout, user request in 0.5.0): left = orbit, right = pan, middle = zoom. There are no presets any more;
// single bindings are changed in Settings > Controls.
struct Controls {
    Binding orbit{Qt::LeftButton, Qt::NoModifier};
    Binding pan{Qt::RightButton, Qt::NoModifier};
    Binding zoom{Qt::MiddleButton, Qt::NoModifier};  // drag-zoom; the wheel always zooms
    // Rotates the view around the line of sight (turns the picture on the screen like a dial), keeps the model's tilt.
    Binding roll{Qt::LeftButton, Qt::ControlModifier};
    bool invertWheel = false;

    void save() const {
        QSettings s;
        s.beginGroup("controls");
        const Binding* all[4] = {&orbit, &pan, &zoom, &roll};
        const char* names[4] = {"orbit", "pan", "zoom", "roll"};
        for (int i = 0; i < 4; ++i) {
            s.setValue(QString("%1_button").arg(names[i]), int(all[i]->button));
            s.setValue(QString("%1_modifier").arg(names[i]), int(all[i]->modifier));
        }
        s.setValue("invertWheel", invertWheel);
    }

    static Controls load() {
        QSettings s;
        s.beginGroup("controls");
        Controls c;
        Binding* all[4] = {&c.orbit, &c.pan, &c.zoom, &c.roll};
        const char* names[4] = {"orbit", "pan", "zoom", "roll"};
        for (int i = 0; i < 4; ++i) {
            all[i]->button = Qt::MouseButton(
                s.value(QString("%1_button").arg(names[i]), int(all[i]->button)).toInt());
            all[i]->modifier = Qt::KeyboardModifier(
                s.value(QString("%1_modifier").arg(names[i]), int(all[i]->modifier)).toInt());
        }
        c.invertWheel = s.value("invertWheel", false).toBool();
        return c;
    }
};
