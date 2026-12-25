#include "SettingsDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QDir>
#include <QSettings>
#include <QSlider>
#include <QFormLayout>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QTableWidget>
#include <QPainter>
#include <QVBoxLayout>
#include <algorithm>
#include <functional>

#include "BackgroundParts.h"
#include "Formats.h"
#include "Icons.h"
#include "ModelCache.h"
#include "ModernStyle.h"
#include "WindowsIntegration.h"
#include "Translate.h"

namespace {

// Square, dark checkbox with a thin border and a check mark, drawn by hand so it needs no image plugins.
class FlatCheckBox : public QCheckBox {
public:
    explicit FlatCheckBox(const QString& text) : QCheckBox(text) {
        setAttribute(Qt::WA_Hover);
        setCursor(Qt::PointingHandCursor);
    }

    QSize sizeHint() const override {
        const QFontMetrics fm(font());
        return {kBox + kGap + fm.horizontalAdvance(text()) + 2, std::max(kBox + 4, fm.height() + 4)};
    }
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF box(0.5, (height() - kBox) / 2.0 + 0.5, kBox - 1, kBox - 1);
        const QColor win = palette().color(QPalette::Window);
        p.setBrush(win.lightness() < 128 ? win.lighter(135) : win.darker(104));
        QColor border = palette().color(QPalette::WindowText);
        border.setAlpha(110);
        p.setPen(QPen(underMouse() || hasFocus() ? palette().color(QPalette::Highlight) : border, 1));
        p.drawRoundedRect(box, 3, 3);
        if (isChecked()) {
            const int icon = kBox - 4;
            const QPixmap pm = renderTablerIcon("check", palette().color(QPalette::WindowText), icon, devicePixelRatioF());
            p.drawPixmap(QPointF(box.center().x() - icon / 2.0, box.center().y() - icon / 2.0), pm);
        }
        p.setPen(palette().color(QPalette::WindowText));
        p.drawText(QRect(kBox + kGap, 0, width() - kBox - kGap, height()), Qt::AlignVCenter | Qt::AlignLeft, text());
    }

private:
    static constexpr int kBox = 18, kGap = 10;
};

// A table in the style of a code editor's keyboard-shortcuts list:
// pencil | Command | Keybinding (drawn as key caps) | When | Source.
class BindingTable : public QTableWidget {
public:
    static constexpr int kRowHeight = 30, kHeaderHeight = 36;

    BindingTable() : QTableWidget(0, 5) {
        setHorizontalHeaderLabels({QString(), tx("Command"), tx("Keybinding"), tx("When"), tx("Source")});
        verticalHeader()->hide();
        verticalHeader()->setDefaultSectionSize(kRowHeight);
        horizontalHeader()->setFixedHeight(kHeaderHeight);
        horizontalHeader()->setHighlightSections(false);
        horizontalHeader()->setSectionsClickable(false);
        horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed);
        horizontalHeader()->setSectionResizeMode(1, QHeaderView::Fixed);
        horizontalHeader()->setSectionResizeMode(2, QHeaderView::Fixed);
        horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
        horizontalHeader()->setSectionResizeMode(4, QHeaderView::Fixed);
        setColumnWidth(0, 36);
        setColumnWidth(1, 195);
        setColumnWidth(2, 215);
        setColumnWidth(4, 84);
        setWordWrap(false);
        setTextElideMode(Qt::ElideRight);
        setShowGrid(false);
        setFrameShape(QFrame::NoFrame);
        setSelectionBehavior(QAbstractItemView::SelectRows);
        setSelectionMode(QAbstractItemView::SingleSelection);
        setEditTriggers(QAbstractItemView::NoEditTriggers);
        setFocusPolicy(Qt::NoFocus);
        setAlternatingRowColors(true);
        setMouseTracking(true);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setStyleSheet(
            "QTableWidget{background:transparent;alternate-background-color:rgba(128,128,128,22);border:none;"
            "outline:0;font-size:13px;}"
            "QTableWidget::item{padding:0 8px;border:none;}"
            "QTableWidget::item:hover{background:rgba(128,128,128,50);}"
            "QTableWidget::item:selected{background:rgba(128,128,128,60);color:palette(window-text);}"
            "QHeaderView{background:transparent;}"
            "QHeaderView::section{background:transparent;color:palette(window-text);border:none;"
            "border-bottom:1px solid palette(mid);padding:0 8px;font-weight:bold;text-align:left;}");
        connect(this, &QTableWidget::cellClicked, this, [this](int row, int col) {
            if (col == 0 && isEditable(row) && onEdit) onEdit(row);
        });
        connect(this, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
            if (isEditable(row) && onEdit) onEdit(row);
        });
    }

    std::function<void(int)> onEdit;  // called with the row when its pencil is clicked

    int addRow(const QString& command, const QStringList& keys, const QString& when, const QString& source,
               bool editable) {
        const int row = rowCount();
        insertRow(row);
        auto* pencil = new QTableWidgetItem;
        if (editable) {
            const QColor fg = palette().color(QPalette::WindowText);
            pencil->setIcon(tablerIcon("pencil", fg, fg, 14, devicePixelRatioF()));
        }
        setItem(row, 0, pencil);
        setItem(row, 1, new QTableWidgetItem(command));
        auto* whenItem = new QTableWidgetItem(when);
        QFont mono(whenItem->font());
        mono.setFamily("Consolas");
        whenItem->setFont(mono);
        setItem(row, 3, whenItem);
        setItem(row, 4, new QTableWidgetItem(source));
        editable_.push_back(editable);
        text_.push_back(QString());
        setKeys(row, keys);
        text_[size_t(row)] = (command + " " + keys.join(" ") + " " + when + " " + source).toLower();
        fitHeight();
        return row;
    }

    void setKeys(int row, const QStringList& keys) {
        auto* w = new QWidget;
        auto* l = new QHBoxLayout(w);
        l->setContentsMargins(8, 0, 8, 0);
        l->setSpacing(4);
        l->setAlignment(Qt::AlignVCenter);
        for (int i = 0; i < keys.size(); ++i) {
            if (i > 0) {
                auto* plus = new QLabel("+");
                plus->setFixedHeight(22);
                plus->setStyleSheet("QLabel{color:palette(placeholder-text);}");
                l->addWidget(plus);
            }
            auto* cap = new QLabel(keys[i]);
            cap->setFixedHeight(22);
            cap->setStyleSheet(
                "QLabel{border:1px solid palette(mid);border-bottom:2px solid palette(mid);border-radius:4px;"
                "padding:1px 6px;background:palette(base);font-family:Consolas;font-size:12px;}");
            l->addWidget(cap);
        }
        l->addStretch(1);
        setCellWidget(row, 2, w);
    }

    // Shows only the rows that contain every search word; returns how many are shown.
    int filter(const QStringList& words) {
        int shown = 0;
        for (int r = 0; r < rowCount(); ++r) {
            bool ok = true;
            for (const QString& w : words) ok = ok && text_[size_t(r)].contains(w);
            setRowHidden(r, !ok);
            shown += ok ? 1 : 0;
        }
        fitHeight();
        return shown;
    }

private:
    bool isEditable(int row) const { return row >= 0 && size_t(row) < editable_.size() && editable_[size_t(row)]; }
    void fitHeight() {
        int visible = 0;
        for (int r = 0; r < rowCount(); ++r) visible += isRowHidden(r) ? 0 : 1;
        setFixedHeight(kHeaderHeight + visible * kRowHeight + 2);
    }
    std::vector<bool> editable_;
    std::vector<QString> text_;
};

const Qt::MouseButton kButtons[] = {Qt::LeftButton, Qt::MiddleButton, Qt::RightButton};
const Qt::KeyboardModifier kMods[] = {Qt::NoModifier, Qt::ShiftModifier, Qt::ControlModifier, Qt::AltModifier};
}  // namespace

SettingsDialog::SettingsDialog(const Controls& initial, int meshQuality, const PlateSettings& plate, QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(tx("Settings"));
    resize(900, 600);
    setStyleSheet(
        "QDialog{background:palette(window);}"
        "QLabel,QCheckBox{font-size:13px;}"
        "QLineEdit{border:1px solid palette(mid);border-radius:6px;padding:7px 10px;font-size:13px;"
        "background:palette(base);}"
        "QLineEdit:focus{border-color:palette(highlight);}"
        "QPushButton{padding:7px 14px;}"  // buttons and scroll bars: app-wide look in ModernStyle.h
        "QListWidget{border:none;background:transparent;outline:0;font-size:13px;}"
        "QListWidget::item{padding:5px 10px;border-left:2px solid transparent;}"
        "QListWidget::item:hover{background:palette(midlight);}"
        "QListWidget::item:selected{background:transparent;color:palette(text);font-weight:bold;"
        "border-left:2px solid palette(highlight);}"
        "QScrollArea{background:transparent;border:none;}"
        "QScrollArea > QWidget > QWidget{background:transparent;}");

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(18, 16, 18, 16);
    root->setSpacing(14);

    search_ = new QLineEdit;
    search_->setPlaceholderText(tx("Search settings"));
    search_->setClearButtonEnabled(true);
    search_->setContextMenuPolicy(Qt::NoContextMenu);  // Qt's own menu (Undo, Paste, ...) is English only; Ctrl+V still works
    root->addWidget(search_);

    auto* body = new QHBoxLayout;
    body->setSpacing(24);
    categories_ = new QListWidget;
    categories_->setFixedWidth(170);
    body->addWidget(categories_);

    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* page = new QWidget;
    itemsLayout_ = new QVBoxLayout(page);
    itemsLayout_->setContentsMargins(0, 0, 14, 0);
    itemsLayout_->setSpacing(26);
    heading_ = new QLabel;
    heading_->setStyleSheet("QLabel{font-size:24px;font-weight:bold;}");
    itemsLayout_->addWidget(heading_);
    scroll->setWidget(page);
    body->addWidget(scroll, 1);
    root->addLayout(body, 1);

    const int generalCat = addCategory(tx("General"));  // first category = the page Settings opens on
    const int controlsCat = addCategory(tx("Controls"));
    const int shortcutsCat = addCategory(tx("Shortcuts"));
    const int meshCat = addCategory(tx("Mesh quality"));
    const int plateCat = addCategory(tx("Print plate"));
    const int backgroundCat = addCategory(tx("Background Part"));
    const int cacheCat = addCategory(tx("Cache"));
    buildGeneralItems(generalCat);
    buildControlsItems(controlsCat);
    buildShortcutItems(shortcutsCat);
    buildMeshItems(meshCat, meshQuality);
    buildPlateItems(plateCat, plate);
    buildBackgroundItems(backgroundCat);
    buildCacheItems(cacheCat);

    empty_ = new QLabel(tx("No settings found."));
    empty_->setStyleSheet("QLabel{color:palette(placeholder-text);}");
    itemsLayout_->addWidget(empty_);
    itemsLayout_->addStretch(1);

    auto* box = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    box->button(QDialogButtonBox::Save)->setText(tx("Save"));
    box->button(QDialogButtonBox::Cancel)->setText(tx("Cancel"));
    connect(box, &QDialogButtonBox::accepted, this, &SettingsDialog::accept);
    connect(box, &QDialogButtonBox::rejected, this, &SettingsDialog::reject);
    // Footer: app name and version on the left, Save / Cancel on the right.
#ifndef CADSCOUT_VERSION
#define CADSCOUT_VERSION "dev"
#endif
    auto* version = new QLabel(QString("CADscout %1").arg(CADSCOUT_VERSION));
    version->setStyleSheet("QLabel{color:palette(placeholder-text);}");
    auto* footer = new QHBoxLayout;
    footer->addWidget(version);
    footer->addStretch(1);
    footer->addWidget(box);
    root->addLayout(footer);

    connect(categories_, &QListWidget::currentRowChanged, this, [this] { refresh(); });
    connect(search_, &QLineEdit::textChanged, this, [this] { refresh(); });
    categories_->setCurrentRow(0);
    apply(initial);
    refresh();
}

int SettingsDialog::addCategory(const QString& name) {
    categoryNames_ << name;
    categories_->addItem(name);
    return categoryNames_.size() - 1;
}

// One setting: dim "Category:" prefix with a bold name, a dim description, then the control.
void SettingsDialog::addItem(int category, const QString& title, const QString& description, QWidget* control) {
    auto* w = new QWidget;
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(4);

    QColor dimColor = palette().color(QPalette::WindowText);
    dimColor.setAlpha(140);
    const QString dim = QString("rgba(%1,%2,%3,%4)")
                            .arg(dimColor.red()).arg(dimColor.green()).arg(dimColor.blue()).arg(dimColor.alpha());
    auto* t = new QLabel(QString("<span style=\"color:%1\">%2: </span><b>%3</b>")
                             .arg(dim, categoryNames_[category].toHtmlEscaped(), title.toHtmlEscaped()));
    v->addWidget(t);
    if (!description.isEmpty()) {
        auto* d = new QLabel(description);
        d->setWordWrap(true);
        d->setStyleSheet("QLabel{color:palette(placeholder-text);}");
        v->addWidget(d);
    }
    v->addSpacing(4);
    v->addWidget(control, 0, Qt::AlignLeft);

    itemsLayout_->addWidget(w);
    items_.push_back({w, category, (categoryNames_[category] + " " + title + " " + description).toLower()});
}

void SettingsDialog::addWide(int category, const QString& description, QWidget* control, const QString& keywords,
                             QTableWidget* table) {
    auto* w = new QWidget;
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(10);
    if (!description.isEmpty()) {
        auto* d = new QLabel(description);
        d->setWordWrap(true);
        d->setStyleSheet("QLabel{color:palette(placeholder-text);}");
        v->addWidget(d);
    }
    v->addWidget(control);
    itemsLayout_->addWidget(w);
    items_.push_back({w, category, (categoryNames_[category] + " " + keywords).toLower(), table});
}

void SettingsDialog::buildGeneralItems(int cat) {
    arrows_ = new FlatCheckBox(tx("Left / Right arrow keys open the previous / next model in the same folder"));
    arrows_->setChecked(QSettings().value("browse/arrowKeys", true).toBool());
    addItem(cat, tx("Browse files"), tx("Prepare up to three nearby files on each side in memory for faster browsing."), arrows_);

    keepCamera_ = new FlatCheckBox(tx("Keep the camera angle when the arrow keys open another file"));
    keepCamera_->setChecked(QSettings().value("browse/keepCamera", true).toBool());
    addItem(cat, tx("Keep view"),
            tx("The next or previous file is shown from the same angle and zoom as the one before, so different versions "
               "of the same part can be compared. Turn this off to fit every file to the view instead."),
            keepCamera_);

    reload_ = new FlatCheckBox(tx("Reload the model when its file changes"));
    reload_->setChecked(QSettings().value("browse/autoReload", true).toBool());
    addItem(cat, tx("Reload"),
            tx("Useful when you export a model from a CAD or slicer program and keep CADscout open: the view updates by "
            "itself a moment after the file has been saved, and the camera stays where it is. F5 reloads by hand."),
            reload_);

    units_ = new ModernComboBox;
    units_->addItems({tx("Millimetres (mm)"), tx("Inches (in)")});
    units_->setCurrentIndex(QSettings().value("display/inches", false).toBool() ? 1 : 0);
    units_->setFixedWidth(220);
    addItem(cat, tx("Size units"),
            tx("The unit of the sizes in the status bar. Inches only apply to files whose unit is known to be "
            "millimetres (STEP, IGES, BREP, STL, 3MF); other files show their numbers as they are."),
            units_);

    perspective_ = new FlatCheckBox(tx("Perspective view (far things look smaller)"));
    perspective_->setChecked(QSettings().value("view/perspective", false).toBool());
    addItem(cat, tx("View"), tx("Off: parallel view, where sizes do not change with the distance, as usual in CAD."),
            perspective_);

    explorerMenu_ = new FlatCheckBox(tx("Show \"View with CADscout\" when you right-click a model file in Explorer"));
    explorerMenu_->setChecked(QSettings().value("windows/explorerMenu", true).toBool());
    addItem(cat, tx("Right-click menu"),
            tx("On Windows 11 the entry is under \"Show more options\" (or Shift + right-click). It always starts the copy of "
               "CADscout that ran last, so after moving the program folder, start it once from its new place."),
            explorerMenu_);

    startMenu_ = new FlatCheckBox(tx("Show CADscout in the Start menu and in Windows search"));
    startMenu_->setChecked(QSettings().value("windows/startMenu", true).toBool());
    addItem(cat, tx("Start menu"),
            tx("Adds a \"CADscout\" shortcut to your Start menu, so typing \"CADscout\" in Windows search finds it like "
               "any installed app."),
            startMenu_);

    auto* uninstall = new QPushButton(tx("Uninstall CADscout..."));
    connect(uninstall, &QPushButton::clicked, this, [this] {
        QMessageBox box(QMessageBox::Warning, tx("Uninstall CADscout"),
                        tx("This removes CADscout from this PC:\n\n"
                           "- the program folder %1\n"
                           "- its settings, background part list and cache\n"
                           "- the right-click entry, the Start menu shortcut and the \"Open with\" entries\n\n"
                           "Your model files are not touched. Close other CADscout windows first. CADscout closes when it "
                           "is done.").arg(WindowsIntegration::programFolder()),
                        QMessageBox::NoButton, this);
        QPushButton* yes = box.addButton(tx("Uninstall"), QMessageBox::DestructiveRole);
        box.addButton(tx("Cancel"), QMessageBox::RejectRole);
        box.exec();
        if (box.clickedButton() != yes) return;
        uninstallRequested_ = true;
        reject();  // nothing else from this window is saved
    });
    addItem(cat, tx("Uninstall"),
            tx("Removes CADscout and everything it saved on this PC."), uninstall);
}

void SettingsDialog::buildControlsItems(int cat) {
    // The bindings are kept in these (hidden) boxes; the table shows them and the pencil edits them.
    for (int i = 0; i < kBindings; ++i) {
        button_[i] = new ModernComboBox(this);
        button_[i]->addItems({tx("Left"), tx("Middle"), tx("Right")});
        button_[i]->hide();
        modifier_[i] = new ModernComboBox(this);
        modifier_[i]->addItems({tx("None"), "Shift", "Ctrl", "Alt"});
        modifier_[i]->hide();
    }

    auto* table = new BindingTable;
    controlsTable_ = table;
    const char* names[kBindings] = {"Orbit", "Pan", "Zoom (drag)", "Rotate view (roll)"};
    for (int i = 0; i < kBindings; ++i) table->addRow(tx(names[i]), {}, tx("3D view"), tx("Default"), true);
    table->addRow(tx("Zoom (wheel)"), {tx("Mouse Wheel")}, tx("3D view"), tx("Built-in"), false);
    table->addRow(tx("Select part / plate"), {tx("Left Button")}, tx("3D view"), tx("Built-in"), false);
    table->onEdit = [this](int r) {
        if (r < kBindings) editBinding(r);
    };
    addWide(cat, tx("Mouse controls of the 3D view. Click the pencil to change a binding."), table,
            "orbit pan zoom roll rotate turn wheel mouse select part plate bindings", table);

    invert_ = new FlatCheckBox(tx("Reverse the direction of mouse wheel zoom"));
    addItem(cat, tx("Invert wheel"), QString(), invert_);

    turntable_ = new FlatCheckBox(tx("Keep the model upright while orbiting (turntable)"));
    addItem(cat, tx("Orbit style"),
            tx("On: moving the mouse sideways turns the model around its up axis and up/down tilts it, so it never tips "
               "over when the mouse moves in circles. Choose the up axis (X, Y or Z) below the view cube. Off: free rotation in "
               "every direction."),
            turntable_);
}

void SettingsDialog::buildShortcutItems(int cat) {
    auto* table = new BindingTable;
    table->addRow(tx("Open model"), {"Ctrl", "O"}, tx("Anywhere"), tx("Built-in"), false);
    table->addRow(tx("Fit to view"), {"F"}, tx("Anywhere"), tx("Built-in"), false);
    table->addRow(tx("Next file in folder"), {"→"}, tx("Model loaded"), tx("Built-in"), false);
    table->addRow(tx("Previous file in folder"), {"←"}, tx("Model loaded"), tx("Built-in"), false);
    table->addRow(tx("Snapshot"), {"Ctrl", "C"}, tx("Model loaded"), tx("Built-in"), false);
    table->addRow(tx("Reload file"), {"F5"}, tx("Model loaded"), tx("Built-in"), false);
    table->addRow(tx("Move the section plane by one step"), {"↑ / ↓"}, tx("Section view on"), tx("Built-in"), false);
    table->addRow(tx("Probe: coordinates of the point under the mouse"), {"."}, tx("Model loaded"), tx("Built-in"), false);
    table->addRow(tx("Open in new window"), {"Ctrl", "N"}, tx("Anywhere"), tx("Built-in"), false);
    table->addRow(tx("Cancel loading"), {"Esc"}, tx("While a file loads"), tx("Built-in"), false);
    table->addRow(tx("Hide a part, make it transparent"), {tx("Right Button")}, tx("Click on a part"), tx("Built-in"), false);
    table->addRow(tx("Show / hide the parts tree"), {"T"}, tx("Anywhere"), tx("Built-in"), false);
    table->addRow(tx("Select several parts"), {"Ctrl", tx("Click")}, tx("View and parts tree"), tx("Built-in"), false);
    table->addRow(tx("Show / hide background parts"), {"B"}, tx("Background part set"), tx("Built-in"), false);
    table->addRow(tx("Show / hide project information"), {"I"}, tx("3MF project loaded"), tx("Built-in"), false);
    table->addRow(tx("About CADscout"), {"F1"}, tx("Anywhere"), tx("Built-in"), false);
    table->addRow(tx("Close the info popup"), {"Esc"}, tx("Anywhere"), tx("Built-in"), false);
    addWide(cat, tx("Keyboard shortcuts of the viewer. They are fixed and cannot be changed."), table,
            "keyboard keys shortcuts open fit edges home tree popup background", table);
}

// Shows the current bindings (modifier + mouse button) in the table; marks rows that differ from the defaults.
void SettingsDialog::refreshControlsTable() {
    if (!controlsTable_) return;
    auto* table = static_cast<BindingTable*>(controlsTable_);
    static const char* buttonNames[3] = {"Left Button", "Middle Button", "Right Button"};
    static const char* modifierNames[4] = {"", "Shift", "Ctrl", "Alt"};
    const Controls def;
    const Binding* defs[kBindings] = {&def.orbit, &def.pan, &def.zoom, &def.roll};
    for (int i = 0; i < kBindings; ++i) {
        const int b = button_[i]->currentIndex(), m = modifier_[i]->currentIndex();
        QStringList keys;
        if (m > 0) keys << modifierNames[m];
        keys << tx(buttonNames[b]);
        table->setKeys(i, keys);
        const bool isDefault = kButtons[b] == defs[i]->button && kMods[m] == defs[i]->modifier;
        table->item(i, 4)->setText(isDefault ? tx("Default") : tx("Custom"));
    }
}

void SettingsDialog::editBinding(int i) {
    static const char* names[kBindings] = {"Orbit", "Pan", "Zoom (drag)", "Rotate view (roll)"};
    QDialog dlg(this);
    dlg.setWindowTitle(tx("Change binding: %1").arg(tx(names[i])));
    auto* v = new QVBoxLayout(&dlg);
    v->setContentsMargins(18, 16, 18, 16);
    v->setSpacing(14);
    auto* form = new QFormLayout;
    form->setHorizontalSpacing(16);
    form->setVerticalSpacing(10);
    auto* b = new ModernComboBox;
    b->addItems({tx("Left"), tx("Middle"), tx("Right")});
    b->setCurrentIndex(button_[i]->currentIndex());
    b->setFixedWidth(200);
    auto* m = new ModernComboBox;
    m->addItems({tx("None"), "Shift", "Ctrl", "Alt"});
    m->setCurrentIndex(modifier_[i]->currentIndex());
    m->setFixedWidth(200);
    form->addRow(tx("Mouse button"), b);
    form->addRow(tx("Modifier key"), m);
    v->addLayout(form);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    box->button(QDialogButtonBox::Ok)->setText(tx("OK"));
    box->button(QDialogButtonBox::Cancel)->setText(tx("Cancel"));
    connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    v->addWidget(box);
    if (dlg.exec() == QDialog::Accepted) {
        button_[i]->setCurrentIndex(b->currentIndex());
        modifier_[i]->setCurrentIndex(m->currentIndex());
        refreshControlsTable();
    }
}

void SettingsDialog::buildMeshItems(int cat, int quality) {
    quality_ = new ModernComboBox;
    quality_->addItems({tx("Fast"), tx("Balanced"), tx("High quality")});
    quality_->setFixedWidth(220);
    quality_->setCurrentIndex(std::clamp(quality, 0, 2));
    addItem(cat, tx("Quality"),
            tx("Fast: coarser curves, lowest memory and quickest loading. Balanced: good looking curves at a reasonable "
            "load time. High quality: very smooth curves, slower loading and more memory. "
            "Applies to files opened after saving."),
            quality_);
}

void SettingsDialog::buildCacheItems(int cat) {
    cacheOn_ = new FlatCheckBox(tx("Remember models so they open faster next time"));
    cacheOn_->setChecked(ModelCache::enabled());
    addItem(cat, tx("Remember models"),
            tx("Keep models on this computer across restarts and compatible updates. "
               "The separate browsing cache in memory also works when this is off."),
            cacheOn_);

    cacheMin_ = new ModernComboBox;
    cacheMin_->addItem(tx("All models"), 0.0);
    for (int seconds : {1, 2, 3, 5, 10, 20, 30})
        cacheMin_->addItem(plural(seconds, "1 second", "%1 seconds"), double(seconds));
    cacheMin_->setCurrentIndex(std::max(0, cacheMin_->findData(ModelCache::minLoadSeconds())));
    cacheMin_->setFixedWidth(220);
    addItem(cat, tx("Minimum load time"),
            tx("Choose All models to remember even files that open in under a second, "
               "or set a minimum load time to save disk space."),
            cacheMin_);

    cacheLimit_ = new ModernComboBox;
    const int limits[] = {500, 1024, 2048, 5120};
    const char* names[] = {"500 MB", "1 GB", "2 GB", "5 GB"};
    for (int i = 0; i < 4; ++i) cacheLimit_->addItem(names[i], limits[i]);
    const int current = ModelCache::limitMegabytes();
    int best = 1;
    for (int i = 0; i < 4; ++i)
        if (limits[i] <= current) best = i;
    cacheLimit_->setCurrentIndex(best);
    cacheLimit_->setFixedWidth(220);
    addItem(cat, tx("Size limit"),
            tx("When the saved models use more space than this, the ones you opened longest ago are deleted first."),
            cacheLimit_);

    // Buttons on one line, the size below them: side by side they are too wide in the longer languages.
    auto* clear = new QWidget;
    auto* column = new QVBoxLayout(clear);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(8);
    auto* row = new QHBoxLayout;
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(12);
    auto* button = new QPushButton(tx("Clear cache now"));
    auto* size = new QLabel;
    auto showSize = [size] {
        const double mb = double(ModelCache::sizeBytes()) / (1024.0 * 1024.0);
        size->setText(tx("Used now: %1 MB").arg(mb, 0, 'f', mb < 10 ? 1 : 0));
    };
    showSize();
    connect(button, &QPushButton::clicked, this, [showSize] {
        ModelCache::clear();
        showSize();
    });
    auto* openFolder = new QPushButton(tx("Open cache folder"));
    connect(openFolder, &QPushButton::clicked, this, [this] {
        if (!ModelCache::openFolder())
            QMessageBox::warning(this, "CADscout", tx("The cache folder could not be opened."));
    });
    row->addWidget(button);
    row->addWidget(openFolder);
    row->addStretch(1);
    column->addLayout(row);
    column->addWidget(size);
    addItem(cat, tx("Saved models"), tx("This takes effect at once, without pressing Save."), clear);
}

void SettingsDialog::buildPlateItems(int cat, const PlateSettings& plate) {
    plateMode_ = new ModernComboBox;
    plateMode_->addItems({tx("Automatic (from the file)"), tx("Custom size"), tx("Hidden")});
    plateMode_->setFixedWidth(220);
    plateMode_->setCurrentIndex(int(plate.mode));
    addItem(cat, tx("Plate"),
            tx("Automatic: Bambu Studio and Orca Slicer files show the printer bed stored in the file, one per plate; "
            "other files show no plate. Custom size: always show one plate of the size below, centred under the "
            "model. Hidden: never show a plate."),
            plateMode_);

    auto* size = new QWidget;
    auto* row = new QHBoxLayout(size);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(8);
    auto makeSpin = [](double value) {
        auto* spin = new ModernDoubleSpinBox;
        spin->setRange(50.0, 2000.0);
        spin->setDecimals(0);
        spin->setSuffix(" mm");
        spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
        spin->setContextMenuPolicy(Qt::NoContextMenu);  // Qt's own menu is English only
        spin->setFixedWidth(100);
        spin->setValue(value);
        return spin;
    };
    plateWidth_ = makeSpin(plate.width);
    plateDepth_ = makeSpin(plate.depth);
    row->addWidget(new QLabel(tx("Width")));
    row->addWidget(plateWidth_);
    row->addSpacing(10);
    row->addWidget(new QLabel(tx("Depth")));
    row->addWidget(plateDepth_);
    addItem(cat, tx("Custom size"), tx("Plate width (X) and depth (Y) in millimetres. Used when Plate is set to Custom size."), size);

    auto updateEnabled = [this] {
        const bool custom = plateMode_->currentIndex() == int(PlateSettings::Mode::Custom);
        plateWidth_->setEnabled(custom);
        plateDepth_->setEnabled(custom);
    };
    connect(plateMode_, &QComboBox::currentIndexChanged, this, updateEnabled);
    updateEnabled();
}

// Thin rounded track and a round handle, like the app's other controls (ModernStyle.h has no slider look).
static const char* const kSliderStyle =
    "QSlider::groove:horizontal{height:4px;border-radius:2px;background:palette(mid);}"
    "QSlider::sub-page:horizontal{height:4px;border-radius:2px;background:palette(highlight);}"
    "QSlider::sub-page:horizontal:disabled{background:palette(mid);}"
    "QSlider::handle:horizontal{width:16px;height:16px;margin:-6px 0;border-radius:8px;background:palette(highlight);}"
    "QSlider::handle:horizontal:disabled{background:palette(mid);}"
    "QSlider::handle:horizontal:hover{background:palette(highlight);border:2px solid palette(midlight);}";

void SettingsDialog::buildBackgroundItems(int cat) {
    // The list: one row per part, then "Add Part...".
    auto* list = new QWidget;
    auto* v = new QVBoxLayout(list);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(8);
    refRows_ = new QVBoxLayout;
    refRows_->setContentsMargins(0, 0, 0, 0);
    refRows_->setSpacing(6);
    v->addLayout(refRows_);
    auto* add = new QPushButton(tx("Add Part..."));
    const QColor fg = palette().color(QPalette::WindowText);
    add->setIcon(tablerIcon("plus", fg, fg, 16, devicePixelRatioF()));
    add->setToolTip(tx("Add one or more background parts"));
    v->addWidget(add, 0, Qt::AlignLeft);
    connect(add, &QPushButton::clicked, this, [this] {
        const QString dir = refParts_.empty() ? QSettings().value("lastDir").toString()
                                              : QFileInfo(refParts_.back().path).absolutePath();
        const QStringList chosen = QFileDialog::getOpenFileNames(
            this, tx("Add Background Parts"), dir,
            tx("3D Models") + " (" + modelFilterPatterns() + ");;" + tx("All Files") + " (*.*)");
        bool added = false;
        for (const QString& f : chosen) {
            const bool known = std::any_of(refParts_.begin(), refParts_.end(), [&](const BackgroundPart& p) {
                return QFileInfo(p.path).absoluteFilePath().compare(QFileInfo(f).absoluteFilePath(), Qt::CaseInsensitive) == 0;
            });
            if (known) continue;
            BackgroundPart part;
            part.path = QFileInfo(f).absoluteFilePath();
            part.opacity = refOpacity_ ? refOpacity_->value() : 40;  // starts at the shared opacity
            refParts_.push_back(part);
            added = true;
        }
        if (!added) return;
        refVisible_->setChecked(true);  // a new part should be seen
        rebuildBackgroundRows();
    });
    refParts_ = loadBackgroundParts();
    addItem(cat, tx("Parts"),
            tx("Models that are always shown together with the file you open, for example the parts that the open part "
               "mounts to. They stay when you open other files, so you can see how different versions of a part fit. They "
               "are drawn where their own files put them and cannot be clicked. The folder button picks a different file "
               "for a row, the minus button removes it. You can also choose \"Add as Background Part\" in the menu of the "
               "file name at the top. Under each row, \"Own opacity\" gives that part its own opacity instead of the "
               "shared one, and \"Show edges\" switches its edge lines on or off. Background parts are always kept in "
               "the cache, so they appear quickly at every start."),
            list);
    rebuildBackgroundRows();

    auto* opacityRow = new QWidget;
    auto* orow = new QHBoxLayout(opacityRow);
    orow->setContentsMargins(0, 0, 0, 0);
    orow->setSpacing(12);
    refOpacity_ = new QSlider(Qt::Horizontal);
    refOpacity_->setRange(5, 100);
    refOpacity_->setSingleStep(5);
    refOpacity_->setPageStep(10);
    refOpacity_->setFixedWidth(260);
    refOpacity_->setCursor(Qt::PointingHandCursor);
    refOpacity_->setStyleSheet(kSliderStyle);
    refOpacity_->setValue(std::clamp(QSettings().value("background/opacity", 40).toInt(), 5, 100));
    auto* value = new QLabel;
    value->setMinimumWidth(48);
    auto showValue = [this, value] { value->setText(QString("%1 %").arg(refOpacity_->value())); };
    showValue();
    connect(refOpacity_, &QSlider::valueChanged, this, showValue);
    orow->addWidget(refOpacity_);
    orow->addWidget(value);
    addItem(cat, tx("Opacity"),
            tx("How solid the background parts look (all parts without \"Own opacity\"). Below 100 % they are "
               "see-through, so the open model stays visible inside and behind them."),
            opacityRow);

    refVisible_ = new FlatCheckBox(tx("Show the background parts"));
    refVisible_->setChecked(QSettings().value("background/visible", true).toBool());
    addItem(cat, tx("Show"), tx("The B key shows and hides all background parts at any time."), refVisible_);
}

void SettingsDialog::rebuildBackgroundRows() {
    while (QLayoutItem* item = refRows_->takeAt(0)) {
        if (QWidget* w = item->widget()) w->deleteLater();
        delete item;
    }
    if (refParts_.empty()) {
        auto* none = new QLabel(tx("No background parts yet."));
        none->setStyleSheet("QLabel{color:palette(placeholder-text);}");
        refRows_->addWidget(none);
        return;
    }
    const QColor fg = palette().color(QPalette::WindowText);
    for (int i = 0; i < int(refParts_.size()); ++i) {
        const BackgroundPart& part = refParts_[size_t(i)];
        auto* rowWidget = new QWidget;
        auto* lines = new QVBoxLayout(rowWidget);
        lines->setContentsMargins(0, 0, 0, 4);
        lines->setSpacing(4);
        auto* row = new QHBoxLayout;
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(6);
        auto* path = new QLineEdit(QDir::toNativeSeparators(part.path));
        path->setReadOnly(true);
        path->setContextMenuPolicy(Qt::NoContextMenu);
        path->setFixedWidth(400);
        path->setCursorPosition(0);
        path->setToolTip(path->text());
        if (!QFileInfo::exists(part.path)) path->setStyleSheet("QLineEdit{color:#d9534f;}");  // file is missing
        auto iconButton = [&](const char* icon, const QString& tip) {
            auto* b = new QPushButton;
            b->setIcon(tablerIcon(icon, fg, fg, 16, devicePixelRatioF()));
            b->setToolTip(tip);
            b->setFixedWidth(40);
            b->setCursor(Qt::PointingHandCursor);
            return b;
        };
        auto* choose = iconButton("folder-open", tx("Choose a different file for this row"));
        auto* remove = iconButton("minus", tx("Remove from the background parts"));
        row->addWidget(path);
        row->addWidget(choose);
        row->addWidget(remove);
        row->addStretch(1);
        lines->addLayout(row);

        // Second line: this part's own options.
        auto* options = new QHBoxLayout;
        options->setContentsMargins(12, 0, 0, 0);
        options->setSpacing(10);
        auto* own = new FlatCheckBox(tx("Own opacity"));
        own->setChecked(part.ownOpacity);
        own->setToolTip(tx("Use the opacity next to it for this part instead of the shared one below"));
        auto* slider = new QSlider(Qt::Horizontal);
        slider->setRange(5, 100);
        slider->setSingleStep(5);
        slider->setPageStep(10);
        slider->setFixedWidth(160);
        slider->setCursor(Qt::PointingHandCursor);
        slider->setStyleSheet(kSliderStyle);
        slider->setValue(std::clamp(part.opacity, 5, 100));
        slider->setEnabled(part.ownOpacity);
        auto* value = new QLabel(QString("%1 %").arg(slider->value()));
        value->setMinimumWidth(48);
        value->setEnabled(part.ownOpacity);
        auto* edges = new FlatCheckBox(tx("Show edges"));
        edges->setChecked(part.edges);
        edges->setToolTip(tx("Draw the edge lines of this part"));
        options->addWidget(own);
        options->addWidget(slider);
        options->addWidget(value);
        options->addSpacing(12);
        options->addWidget(edges);
        QStringList notes;  // set in the parts tree at the left of the window
        if (!part.group.isEmpty()) notes << tx("Group: %1").arg(part.group);
        if (!part.visible) notes << tx("hidden in the parts tree");
        if (!notes.isEmpty()) {
            auto* note = new QLabel(notes.join("  ·  "));
            note->setEnabled(false);
            options->addSpacing(12);
            options->addWidget(note);
        }
        options->addStretch(1);
        lines->addLayout(options);
        refRows_->addWidget(rowWidget);

        connect(own, &QCheckBox::toggled, this, [this, i, slider, value](bool on) {
            if (i >= int(refParts_.size())) return;
            refParts_[size_t(i)].ownOpacity = on;
            slider->setEnabled(on);
            value->setEnabled(on);
        });
        connect(slider, &QSlider::valueChanged, this, [this, i, value](int v) {
            if (i >= int(refParts_.size())) return;
            refParts_[size_t(i)].opacity = v;
            value->setText(QString("%1 %").arg(v));
        });
        connect(edges, &QCheckBox::toggled, this, [this, i](bool on) {
            if (i < int(refParts_.size())) refParts_[size_t(i)].edges = on;
        });
        connect(choose, &QPushButton::clicked, this, [this, i] {
            if (i >= int(refParts_.size())) return;
            const QString chosen = QFileDialog::getOpenFileName(
                this, tx("Choose Background Part"), QFileInfo(refParts_[size_t(i)].path).absolutePath(),
                tx("3D Models") + " (" + modelFilterPatterns() + ");;" + tx("All Files") + " (*.*)");
            if (chosen.isEmpty() || i >= int(refParts_.size())) return;
            refParts_[size_t(i)].path = QFileInfo(chosen).absoluteFilePath();
            rebuildBackgroundRows();
        });
        connect(remove, &QPushButton::clicked, this, [this, i] {
            if (i >= int(refParts_.size())) return;
            refParts_.erase(refParts_.begin() + i);
            rebuildBackgroundRows();
        });
    }
}

void SettingsDialog::refresh() {
    const QStringList words = search_->text().trimmed().toLower().split(' ', Qt::SkipEmptyParts);
    const int cat = categories_->currentRow();
    int shown = 0;
    for (const Item& it : items_) {
        bool visible = words.isEmpty() ? it.category == cat : true;
        for (const QString& w : words) visible = visible && it.keywords.contains(w);
        if (it.table) {  // binding tables: a search also narrows the rows
            auto* table = static_cast<BindingTable*>(it.table);
            if (words.isEmpty()) {
                table->filter({});
            } else {
                const int rows = table->filter(words);
                if (rows == 0 && visible) table->filter({});  // words only matched the page title: keep every row
                visible = visible || rows > 0;
            }
        }
        it.widget->setVisible(visible);
        shown += visible ? 1 : 0;
    }
    heading_->setText(words.isEmpty() ? categoryNames_.value(cat) : tx("Search results"));
    empty_->setVisible(shown == 0);
}

bool SettingsDialog::browseWithArrows() const { return arrows_ ? arrows_->isChecked() : true; }

bool SettingsDialog::autoReload() const { return reload_ ? reload_->isChecked() : true; }

bool SettingsDialog::keepCameraWhenBrowsing() const { return keepCamera_ ? keepCamera_->isChecked() : true; }

std::vector<BackgroundPart> SettingsDialog::backgroundParts() const { return refParts_; }

bool SettingsDialog::perspective() const { return perspective_ && perspective_->isChecked(); }

int SettingsDialog::backgroundOpacity() const { return refOpacity_ ? refOpacity_->value() : 40; }

bool SettingsDialog::backgroundVisible() const { return refVisible_ ? refVisible_->isChecked() : true; }

bool SettingsDialog::explorerMenu() const { return explorerMenu_ ? explorerMenu_->isChecked() : true; }

bool SettingsDialog::startMenu() const { return startMenu_ ? startMenu_->isChecked() : true; }

bool SettingsDialog::useInches() const { return units_ ? units_->currentIndex() == 1 : false; }

int SettingsDialog::meshQuality() const { return quality_->currentIndex(); }

bool SettingsDialog::cacheEnabled() const { return cacheOn_ ? cacheOn_->isChecked() : true; }

int SettingsDialog::cacheLimitMegabytes() const { return cacheLimit_ ? cacheLimit_->currentData().toInt() : 2048; }

double SettingsDialog::cacheMinSeconds() const { return cacheMin_ ? cacheMin_->currentData().toDouble() : ModelCache::kDefaultMinLoadSeconds; }

PlateSettings SettingsDialog::plateSettings() const {
    PlateSettings p;
    const int m = plateMode_->currentIndex();
    p.mode = m == 1 ? PlateSettings::Mode::Custom : m == 2 ? PlateSettings::Mode::Hidden : PlateSettings::Mode::Auto;
    p.width = float(plateWidth_->value());
    p.depth = float(plateDepth_->value());
    return p;
}

void SettingsDialog::apply(const Controls& c) {
    const Binding* all[kBindings] = {&c.orbit, &c.pan, &c.zoom, &c.roll};
    for (int i = 0; i < kBindings; ++i) {
        for (int k = 0; k < 3; ++k)
            if (kButtons[k] == all[i]->button) button_[i]->setCurrentIndex(k);
        for (int k = 0; k < 4; ++k)
            if (kMods[k] == all[i]->modifier) modifier_[i]->setCurrentIndex(k);
    }
    invert_->setChecked(c.invertWheel);
    turntable_->setChecked(c.turntable);
    refreshControlsTable();
}

Controls SettingsDialog::controls() const {
    Controls c;
    Binding* all[kBindings] = {&c.orbit, &c.pan, &c.zoom, &c.roll};
    for (int i = 0; i < kBindings; ++i) {
        all[i]->button = kButtons[button_[i]->currentIndex()];
        all[i]->modifier = kMods[modifier_[i]->currentIndex()];
    }
    c.invertWheel = invert_->isChecked();
    c.turntable = turntable_->isChecked();
    return c;
}

void SettingsDialog::accept() {
    const Controls c = controls();
    const Binding* all[kBindings] = {&c.orbit, &c.pan, &c.zoom, &c.roll};
    for (int i = 0; i < kBindings; ++i)
        for (int j = i + 1; j < kBindings; ++j)
            if (all[i]->button == all[j]->button && all[i]->modifier == all[j]->modifier) {
                QMessageBox::warning(this, tx("Conflict"), tx("Two actions use the same button and modifier."));
                return;
            }
    QDialog::accept();
}
