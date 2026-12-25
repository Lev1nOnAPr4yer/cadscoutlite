#include "MainWindow.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QColor>
#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QCollator>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDragEnterEvent>
#include <QDir>
#include <QFileDialog>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QInputDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QCursor>
#include <QProcess>
#include <QPushButton>
#include <QVBoxLayout>
#include <QResizeEvent>
#include <QSettings>
#include <QSemaphore>
#include <QSignalBlocker>
#include <QSlider>
#include <QStyleHints>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <QWindow>
#include <algorithm>
#include <cmath>
#include <limits>
#include <mutex>
#include <stdexcept>

#include "AboutDialog.h"
#include "Updates.h"
#include "BackgroundParts.h"
#include "ClipboardImage.h"
#include "ExtraFormats.h"
#include "SettingsDialog.h"
#include "Translate.h"
#include "Formats.h"
#include "Icons.h"
#include "InfoPanel.h"
#include "ModelCache.h"
#include "ModernStyle.h"
#include "PartsTree.h"
#include "ViewCube.h"
#include "Viewport.h"
#include "WindowsIntegration.h"

namespace {

// Rounded, slightly translucent floating panel that follows the palette (light/dark).
class Panel : public QWidget {
public:
    explicit Panel(QWidget* parent) : QWidget(parent) {}

protected:
    // A click on the card's background stays on the card (it must not turn the model or close the card).
    void mousePressEvent(QMouseEvent* e) override { e->accept(); }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QColor bg = palette().color(QPalette::Window);
        bg.setAlpha(230);
        QColor border = palette().color(QPalette::Mid);
        border.setAlpha(110);
        p.setBrush(bg);
        p.setPen(border);
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 12, 12);
    }
};

// Invisible strip along a window edge/corner that starts a native resize.
class ResizeGrip : public QWidget {
public:
    ResizeGrip(QWidget* parent, Qt::Edges edges, Qt::CursorShape cursor) : QWidget(parent), edges_(edges) {
        setCursor(cursor);
    }

protected:
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && window()->windowHandle()) window()->windowHandle()->startSystemResize(edges_);
    }

private:
    Qt::Edges edges_;
};

// The right edge of the parts tree: drag it to make the tree wider or narrower. Only visible (as a thin line) under the mouse.
class WidthGrip : public QWidget {
public:
    WidthGrip(QWidget* parent, std::function<void(int)> moved) : QWidget(parent), moved_(std::move(moved)) {
        setCursor(Qt::SizeHorCursor);
        setAttribute(Qt::WA_Hover);  // repainted when the mouse enters or leaves
    }

protected:
    void mousePressEvent(QMouseEvent* e) override { e->accept(); }
    void mouseReleaseEvent(QMouseEvent* e) override { e->accept(); }
    void mouseMoveEvent(QMouseEvent* e) override {
        if (e->buttons() & Qt::LeftButton) moved_(mapToParent(e->pos()).x());
    }
    void paintEvent(QPaintEvent*) override {
        if (!underMouse()) return;
        QPainter p(this);
        p.fillRect(QRect(width() / 2 - 1, 0, 2, height()), palette().color(QPalette::Highlight));
    }

private:
    std::function<void(int)> moved_;
};

// Name of the open file in the middle of the top bar. It is shortened in the middle ("long_na...ame.step") when the window is
// narrow and ignores the mouse, so the bar under it still drags and maximizes the window.
class TitleLabel : public QLabel {
public:
    explicit TitleLabel(QWidget* parent) : QLabel(parent) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        QFont f = font();
        f.setPixelSize(13);
        setFont(f);
    }

    // As wide as the text, but it may shrink to nothing (the text is then shortened) so a long name never widens the window.
    QSize sizeHint() const override { return QSize(QLabel::sizeHint().width() + 8, QLabel::sizeHint().height()); }
    QSize minimumSizeHint() const override { return QSize(0, QLabel::minimumSizeHint().height()); }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setPen(palette().color(QPalette::WindowText));
        p.setFont(font());
        p.drawText(rect().adjusted(8, 0, 0, 0), Qt::AlignCenter, fontMetrics().elidedText(text(), Qt::ElideMiddle, width() - 8));
    }
};

const QString kCancelled = QStringLiteral("\x01" "cancelled");  // error text of a load stopped with Cancel

// Model files (the open one, background parts) are read one after the other, never at the same time: the CAD readers keep some
// settings in shared (global) places. Waiting stops when the load is cancelled.
std::mutex g_readMutex;
std::unique_lock<std::mutex> lockReading(const LoadProgress& progress) {
    std::unique_lock<std::mutex> lock(g_readMutex, std::defer_lock);
    while (!lock.try_lock()) {
        if (progress.cancel.load()) throw LoadCancelled();
        QThread::msleep(20);
    }
    return lock;
}

// Thin rounded progress bar. A value below 0 shows a moving piece instead (a step without a percentage).
class ProgressStrip : public QWidget {
public:
    explicit ProgressStrip(QWidget* parent) : QWidget(parent) { setFixedHeight(6); }
    void setValue(float v) {
        value_ = v;
        ++phase_;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        QColor track = palette().color(QPalette::WindowText);
        track.setAlpha(40);
        p.setBrush(track);
        p.drawRoundedRect(QRectF(rect()), 3, 3);
        p.setBrush(QColor(0x2f, 0x9b, 0xff));
        if (value_ >= 0.f) {
            p.drawRoundedRect(QRectF(0, 0, width() * std::clamp(value_, 0.f, 1.f), height()), 3, 3);
        } else {
            const double piece = width() * 0.3, x = std::fmod(phase_ * 8.0, width() + piece) - piece;
            p.drawRoundedRect(QRectF(x, 0, piece, height()), 3, 3);
        }
    }

private:
    float value_ = -1.f;
    int phase_ = 0;
};

}  // namespace

MainWindow::MainWindow() {
    setWindowFlag(Qt::FramelessWindowHint);
    setWindowTitle("CADscout");
    resize(1100, 750);
    restoreGeometry(QSettings().value("window/geometry").toByteArray());
    arrowKeys_ = QSettings().value("browse/arrowKeys", true).toBool();
    autoReload_ = QSettings().value("browse/autoReload", true).toBool();
    keepCameraBrowse_ = QSettings().value("browse/keepCamera", true).toBool();
    inches_ = QSettings().value("display/inches", false).toBool();
    browseTimer_.setSingleShot(true);
    browseTimer_.setInterval(0);
    connect(&browseTimer_, &QTimer::timeout, this, &MainWindow::refreshNeighbours);
    reloadTimer_.setSingleShot(true);
    reloadTimer_.setInterval(800);
    connect(&reloadTimer_, &QTimer::timeout, this, &MainWindow::checkReload);
    connect(&watcher_, &QFileSystemWatcher::fileChanged, this, [this] { scheduleReload(); });
    setAcceptDrops(true);

    viewport_ = new Viewport;
    // The parts tree floats over the view without a background, so the view keeps the whole width of the window.
    tree_ = new PartsTree(viewport_);
    treeWidth_ = std::clamp(QSettings().value("tree/width", 260).toInt(), 180, 900);
    treeGrip_ = new WidthGrip(viewport_, [this](int x) {
        treeWidth_ = std::clamp(x, 180, std::max(180, viewport_->width() * 2 / 3));
        layoutTree();
    });
    auto* central = new QWidget;
    auto* vbox = new QVBoxLayout(central);
    vbox->setContentsMargins(0, 0, 0, 0);
    vbox->setSpacing(0);
    toolbar_ = new QWidget;
    toolbar_->setAttribute(Qt::WA_StyledBackground, true);
    toolbar_->setObjectName("topBar");
    toolbar_->setStyleSheet("#topBar{background:palette(window);border-bottom:1px solid palette(mid);}");
    vbox->addWidget(toolbar_);
    vbox->addWidget(viewport_, 1);
    setCentralWidget(central);
    viewport_->installEventFilter(this);

    const QString btnStyle = QString(
        "QToolButton{border:none;border-radius:8px;padding:0 12px;min-height:38px;"
        "font-size:13px;color:palette(window-text);background:transparent;}"
        "QToolButton:hover{background:palette(midlight);}"
        "QToolButton:pressed{background:palette(mid);}"
        "QToolButton:checked{background:palette(highlight);color:palette(highlighted-text);}"
        "QToolButton:disabled{color:palette(mid);}");

    auto* row = new QHBoxLayout(toolbar_);
    row->setContentsMargins(8, 4, 8, 4);
    row->setSpacing(2);

    auto makeButton = [&](const QString& label, const QString& icon, const QString& tip, bool checkable = false) {
        auto* b = new QToolButton(toolbar_);
        b->setText(label);
        b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        b->setIconSize(QSize(20, 20));
        if (!icon.isEmpty()) setBtnIcon(b, icon);
        b->setToolTip(tip);
        b->setCheckable(checkable);
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
        b->setStyleSheet(btnStyle);
        
        row->addWidget(b);
        return b;
    };

    openBtn_ = makeButton(tx("Open"), "folder-open", tx("Open File"));
    treeBtn_ = new QToolButton(viewport_);
    treeBtn_->setCheckable(true);
    treeBtn_->setChecked(true);
    treeBtn_->setIconSize(QSize(18, 18));
    treeBtn_->setToolTip(tx("Show/hide the parts tree (T)"));
    treeBtn_->setCursor(Qt::PointingHandCursor);
    treeBtn_->setFocusPolicy(Qt::NoFocus);
    treeBtn_->setFixedSize(26, 40);
    treeBtn_->setStyleSheet(
        "QToolButton{border:1px solid palette(mid);border-left:none;border-top-right-radius:8px;"
        "border-bottom-right-radius:8px;background:palette(window);}"
        "QToolButton:hover{background:palette(midlight);}");
    auto* fitBtn = makeButton(tx("Fit"), "arrows-maximize", tx("Fit to view (F)"));
    auto* edgesBtn = makeButton(tx("Edges"), "cube", tx("Show Edges"), true);
    edgesBtn->setChecked(true);
    auto* settingsBtn = makeButton(tx("Settings"), "settings", tx("Settings"));
    auto* aboutBtn = makeButton(tx("About"), "info-circle", tx("About CADscout (F1)"));

    connect(openBtn_, &QToolButton::clicked, this, &MainWindow::openDialog);
    connect(treeBtn_, &QToolButton::toggled, this, &MainWindow::setTreeOpen);
    setupTree();
    connect(fitBtn, &QToolButton::clicked, viewport_, &Viewport::fitToView);
    connect(edgesBtn, &QToolButton::toggled, viewport_, &Viewport::setEdgesVisible);
    connect(settingsBtn, &QToolButton::clicked, this, &MainWindow::openSettings);
    connect(aboutBtn, &QToolButton::clicked, this, &MainWindow::openAbout);

    // Keyboard shortcuts
    auto addShortcut = [this](const QKeySequence& k, auto slot) {
        auto* a = new QAction(this);
        a->setShortcut(k);
        connect(a, &QAction::triggered, this, slot);
        addAction(a);
    };
    addShortcut(QKeySequence::Open, [this] { openDialog(); });
    addShortcut(Qt::Key_F1, [this] { openAbout(); });
    addShortcut(Qt::Key_Escape, [this] {
        if (loading_) cancelLoad();
        if (popup_) popup_->hide();
        viewport_->clearProbe();
        if (sectionCard_ && sectionCard_->isVisible()) showSectionCard(false);
        if (infoTab_ && infoTab_->isChecked()) infoTab_->setChecked(false);
    });
    addShortcut(Qt::Key_F, [this] { viewport_->fitToView(); });
    addShortcut(Qt::Key_Right, [this] { browseFolder(+1); });
    addShortcut(Qt::Key_Left, [this] { browseFolder(-1); });
    addShortcut(QKeySequence::Copy, [this] { copyImage(); });
    addShortcut(Qt::Key_F5, [this] { reloadFile(); });
    addShortcut(QKeySequence::New, [this] { newWindow(); });
    addShortcut(Qt::Key_B, [this] { toggleBackground(); });
    addShortcut(Qt::Key_T, [this] { treeBtn_->toggle(); });

    // View cube in the bottom-left corner: a click on a face, edge or corner turns the view to look from there.
    cube_ = new ViewCube(viewport_);
    connect(cube_, &ViewCube::viewRequested, viewport_, &Viewport::setViewDirection);
    connect(viewport_, &Viewport::orientationChanged, cube_, &ViewCube::setOrientation);
    connect(cube_, &ViewCube::upAxisRequested, viewport_, &Viewport::setUpAxis);
    connect(viewport_, &Viewport::upAxisChanged, cube_, &ViewCube::setUpAxis);
    viewport_->goHome();

    fitBtn->hide();
    edgesBtn->hide();
    // Parallel view unless perspective is switched on in Settings > General.
    viewport_->setPerspectiveEnabled(QSettings().value("view/perspective", false).toBool());

    // Bottom-right corner: the section view button; its card opens above it.
    homePanel_ = new Panel(viewport_);
    auto* homeRow = new QHBoxLayout(homePanel_);
    homeRow->setContentsMargins(6, 6, 6, 6);
    sectionBtn_ = new QToolButton(homePanel_);
    sectionBtn_->setCheckable(true);
    sectionBtn_->setIconSize(QSize(20, 20));
    setBtnIcon(sectionBtn_, "cut");
    sectionBtn_->setToolTip(tx("Section View"));
    sectionBtn_->setCursor(Qt::PointingHandCursor);
    sectionBtn_->setFocusPolicy(Qt::NoFocus);
    sectionBtn_->setStyleSheet(btnStyle);
    sectionSettingsBtn_ = new QToolButton(homePanel_);
    sectionSettingsBtn_->setCheckable(true);
    sectionSettingsBtn_->setIconSize(QSize(20, 20));
    setBtnIcon(sectionSettingsBtn_, "adjustments-horizontal");
    sectionSettingsBtn_->setToolTip(tx("Section Settings"));
    sectionSettingsBtn_->setCursor(Qt::PointingHandCursor);
    sectionSettingsBtn_->setFocusPolicy(Qt::NoFocus);
    sectionSettingsBtn_->setStyleSheet(btnStyle);
    sectionSettingsBtn_->hide();
    homeRow->setSpacing(4);
    homeRow->addWidget(sectionSettingsBtn_);
    homeRow->addWidget(sectionBtn_);
    connect(sectionBtn_, &QToolButton::toggled, this, &MainWindow::setSectionOn);
    connect(sectionSettingsBtn_, &QToolButton::clicked, this, [this] { showSectionCard(!sectionCard_->isVisible()); });
    buildSectionCard(btnStyle);
    addShortcut(Qt::Key_Up, [this] { stepSection(+1); });
    addShortcut(Qt::Key_Down, [this] { stepSection(-1); });
    addShortcut(Qt::Key_Period, [this] { probeAtCursor(); });

    // Right click in the view (without dragging): hide the part under the cursor, show all again.
    connect(viewport_, &Viewport::contextRequested, this, &MainWindow::showPartMenu);

    // Progress card at the bottom of the view while a file loads (shown only when loading takes a moment).
    loadCard_ = new Panel(viewport_);
    auto* cardBox = new QVBoxLayout(loadCard_);
    cardBox->setContentsMargins(16, 12, 16, 12);
    cardBox->setSpacing(10);
    loadText_ = new QLabel(loadCard_);
    loadText_->setStyleSheet("QLabel{background:transparent;font-size:13px;}");
    auto* barRow = new QHBoxLayout;
    barRow->setSpacing(14);
    loadBar_ = new ProgressStrip(loadCard_);
    cancelBtn_ = new QPushButton(tx("Cancel"), loadCard_);
    cancelBtn_->setCursor(Qt::PointingHandCursor);
    cancelBtn_->setFocusPolicy(Qt::NoFocus);
    cancelBtn_->setToolTip(tx("Stop loading (Esc)"));
    barRow->addWidget(loadBar_, 1);
    barRow->addWidget(cancelBtn_);
    cardBox->addWidget(loadText_);
    cardBox->addLayout(barRow);
    loadCard_->setFixedWidth(400);
    loadCard_->hide();
    connect(cancelBtn_, &QPushButton::clicked, this, &MainWindow::cancelLoad);
    progressTimer_.setInterval(100);
    connect(&progressTimer_, &QTimer::timeout, this, &MainWindow::updateLoadCard);

    // Normal status bar along the bottom of the window (under the tree and the 3D view).
    status_ = new QLabel(central);
    status_->setStyleSheet("QLabel{background:palette(window);color:palette(window-text);"
                           "border-top:1px solid palette(mid);padding:0 12px;font-size:12px;}");
    status_->setFixedHeight(26);
    status_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);  // long text is shortened, not wider than the window
    vbox->addWidget(status_);
    setStatus(tx("Ready"));
    connect(viewport_, &Viewport::partSelected, this, [this](int part) {
        tree_->selectPart(part);
        showPartStatus(part);
    });

    // Click popups for Bambu/Orca files: a plate shows its name and print time, a part its object and filament colour.
    popup_ = new QLabel(viewport_);
    popup_->setTextFormat(Qt::RichText);
    popup_->setAttribute(Qt::WA_TransparentForMouseEvents);  // clicks go through to the view
    popup_->setStyleSheet("QLabel{background:palette(window);color:palette(window-text);border:1px solid palette(mid);"
                          "border-radius:10px;padding:10px 14px;font-size:13px;}");
    popup_->hide();
    auto showPopup = [this](const QString& html, const QPoint& pos) {
        popup_->setText(html);
        popup_->adjustSize();
        const QPoint p(std::clamp(pos.x() + 14, 8, std::max(8, viewport_->width() - popup_->width() - 8)),
                       std::clamp(pos.y() + 14, 8, std::max(8, viewport_->height() - popup_->height() - 8)));
        popup_->move(p);
        popup_->show();
        popup_->raise();
    };
    connect(viewport_, &Viewport::pressed, this, [this] {
        popup_->hide();
        if (sectionCard_ && sectionCard_->isVisible()) showSectionCard(false);  // a click in the view closes the card
    });
    connect(viewport_, &Viewport::graphicsFailed, this,
            [this](const QString& message) { QMessageBox::critical(this, "CADscout", message); });
    connect(viewport_, &Viewport::partClicked, this, [this, showPopup](int part, const QPoint& pos) {
        if (!model_ || part < 0 || size_t(part) >= model_->parts.size()) return;
        const Part& p = model_->parts[size_t(part)];
        if (p.object.empty() && p.filaments.empty()) return;  // not a Bambu/Orca part
        QString html = "<b>" + QString::fromStdString(p.object.empty() ? p.name : p.object).toHtmlEscaped() + "</b>";
        for (const FilamentUse& f : p.filaments) {
            html += "<br>";
            QString line = tx("Filament %1").arg(f.number);
            // Vendor and type read as one item: "Bambu Lab PLA"
            QString material = QString::fromStdString(f.vendor);
            if (!f.type.empty()) material += (material.isEmpty() ? "" : " ") + QString::fromStdString(f.type);
            if (!material.isEmpty()) line += "  ·  " + material;
            if (f.hasColor) {
                const QColor c = QColor::fromRgbF(f.color[0], f.color[1], f.color[2]);
                html += QString("<span style=\"color:%1\">&#9632;</span> ").arg(c.name());
                line += "  ·  " + c.name().toUpper();
            } else {
                line += "  ·  " + tx("Color not set");
            }
            html += line.toHtmlEscaped();
        }
        showPopup(html, pos);
    });
    connect(viewport_, &Viewport::plateClicked, this, [this, showPopup](int plate, const QPoint& pos) {
        if (!model_ || plate < 0 || size_t(plate) >= model_->plates.size()) return;
        const PlateShape& pl = model_->plates[size_t(plate)];
        QString time = tx("Not available (file is not sliced)");
        if (pl.printSeconds >= 0) {
            const int total = int(pl.printSeconds + 0.5), h = total / 3600, m = (total % 3600) / 60;
            time = h > 0 ? QString("%1 h %2 m").arg(h).arg(m, 2, 10, QLatin1Char('0')) : QString("%1 m").arg(m);
        }
        showPopup("<b>" + (pl.name.empty() ? tx("Plate") : QString::fromStdString(pl.name)).toHtmlEscaped() + "</b><br>" +
                      tx("Print time: %1").arg(time).toHtmlEscaped(),
                  pos);
    });

    // Project information (3MF files): a small tab at the top right opens a panel with the file's own information.
    infoPanel_ = new InfoPanel(viewport_);
    infoPanel_->hide();
    infoTab_ = new QToolButton(viewport_);
    infoTab_->setCheckable(true);
    infoTab_->setIconSize(QSize(18, 18));
    setBtnIcon(infoTab_, "printer");
    infoTab_->setToolTip(tx("Project information (I)"));
    infoTab_->setCursor(Qt::PointingHandCursor);
    infoTab_->setFocusPolicy(Qt::NoFocus);
    infoTab_->setFixedSize(36, 56);  // wide enough that the icon has room on both sides of its rounded left edge
    infoTab_->setStyleSheet(
        "QToolButton{border:1px solid palette(mid);border-right:none;border-top-left-radius:10px;"
        "border-bottom-left-radius:10px;background:palette(window);padding-left:4px;}"
        "QToolButton:hover{background:palette(midlight);}"
        "QToolButton:checked{background:palette(midlight);}");
    infoTab_->hide();
    infoTab_->installEventFilter(this);
    connect(infoTab_, &QToolButton::toggled, this, [this](bool open) {
        infoPanel_->setVisible(open);
        layoutOverlays();
    });
    addShortcut(Qt::Key_I, [this] {
        if (infoTab_->isVisible()) infoTab_->toggle();
    });

    hint_ = new QLabel(tx("Drop a 3D model here\nor press Ctrl+O"), viewport_);
    hint_->setAlignment(Qt::AlignCenter);
    hint_->setAttribute(Qt::WA_TransparentForMouseEvents);
    hint_->setStyleSheet("QLabel{color:palette(placeholder-text);font-size:18px;background:transparent;}");

    // Follow the Windows light/dark setting
    auto applyScheme = [this](Qt::ColorScheme s) {
        dark_ = s == Qt::ColorScheme::Dark;
        viewport_->setDarkTheme(dark_);
        refreshIcons();
    };
    applyScheme(QGuiApplication::styleHints()->colorScheme());
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, applyScheme);

    brandLabel_ = new QLabel(toolbar_);
    brandLabel_->setWordWrap(false);  // always one line
    brandLabel_->setAttribute(Qt::WA_TransparentForMouseEvents);  // the bar under it still drags the window
    brandLabel_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    brandLabel_->setStyleSheet("QLabel{font-size:15px;font-weight:bold;background:transparent;padding:0 12px 0 6px;}");
    row->insertWidget(0, brandLabel_);
    row->setAlignment(brandLabel_, Qt::AlignVCenter);
    updateBrand();
    // The name of the open file sits in the middle of the bar; a small arrow next to it opens the same menu as a right click.
    nameBox_ = new QWidget(toolbar_);
    nameBox_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    auto* nameRow = new QHBoxLayout(nameBox_);
    nameRow->setContentsMargins(0, 0, 0, 0);
    nameRow->setSpacing(0);
    titleLabel_ = new TitleLabel(nameBox_);
    nameRow->addStretch(1);
    nameRow->addWidget(titleLabel_);
    nameRow->addStretch(1);
    row->addWidget(nameBox_, 1);
    row->setContentsMargins(8, 0, 0, 0);
    // Icon-only buttons: Open on the left; About and Settings go right, before the window controls.
    row->removeWidget(settingsBtn);
    row->removeWidget(aboutBtn);
    auto* updateBtn = makeButton(tx("Update"), "update", tx("Update CADscout"));
    Updates::attach(updateBtn);
    row->addWidget(aboutBtn);
    row->addWidget(settingsBtn);
    // Small arrow right of Open: recent files.
    recentBtn_ = makeButton(QString(), "chevron-down", tx("Recent Files"));
    recentBtn_->setToolButtonStyle(Qt::ToolButtonIconOnly);
    recentBtn_->setIconSize(QSize(16, 16));
    recentBtn_->setFixedSize(24, 46);
    recentBtn_->setStyleSheet(btnStyle + "QToolButton{padding:0;}");
    row->removeWidget(recentBtn_);
    row->insertWidget(row->indexOf(openBtn_) + 1, recentBtn_);
    row->setAlignment(recentBtn_, Qt::AlignVCenter);
    connect(recentBtn_, &QToolButton::clicked, this, &MainWindow::showRecentMenu);
    // Arrow right of the file name: the same menu as a right click on the bar (Reload, Show in folder, ...), so it can be found.
    nameArrow_ = new QToolButton(nameBox_);
    nameArrow_->setIconSize(QSize(14, 14));
    setBtnIcon(nameArrow_, "chevron-down");
    nameArrow_->setToolTip(tx("Filename Menu"));
    nameArrow_->setCursor(Qt::PointingHandCursor);
    nameArrow_->setFocusPolicy(Qt::NoFocus);
    nameArrow_->setFixedSize(20, 30);
    // padding-top moves the arrow down a little: the arrow shape sits higher than the middle of the letters next to it
    nameArrow_->setStyleSheet(btnStyle + "QToolButton{padding:7px 0 0 0;min-height:0;}");
    nameArrow_->hide();  // shown once a file is open
    nameRow->insertWidget(nameRow->count() - 1, nameArrow_);  // between the name and the right-hand stretch
    connect(nameArrow_, &QToolButton::clicked, this, [this] {
        showBarMenu(nameArrow_->mapToGlobal(QPoint(0, nameArrow_->height())));
        clearStuckHover(nameArrow_);
    });
    for (QToolButton* b : {openBtn_, updateBtn, aboutBtn, settingsBtn}) {
        b->setText(QString());
        b->setToolButtonStyle(Qt::ToolButtonIconOnly);
        b->setFixedSize(46, 46);
        row->setAlignment(b, Qt::AlignVCenter);
    }
    buildWindowControls(row, btnStyle);
    if (QSettings().value("tree/visible", true).toBool()) setTreeOpen(true);
    else treeBtn_->setChecked(false);
    layoutOverlays();

    // Background parts: their look now, the files once the window is up (a file given on the command line starts first).
    viewport_->setBackgroundOpacity(float(std::clamp(QSettings().value("background/opacity", 40).toInt(), 5, 100)) / 100.f);
    viewport_->setBackgroundVisible(QSettings().value("background/visible", true).toBool());
    QTimer::singleShot(0, this, [this] { loadBackgrounds(); });

    // Right-click entry, Start menu shortcut and "Open with" name, pointing at this exe (a moved folder is picked up here).
    QTimer::singleShot(1500, this, [] {
        WindowsIntegration::apply(QSettings().value("windows/explorerMenu", true).toBool(),
                                  QSettings().value("windows/startMenu", true).toBool());
    });
}

MainWindow::~MainWindow() { stopLoaders(); }

void MainWindow::startLoader(QThread* thread, bool speculative) {
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    loaders_.erase(std::remove_if(loaders_.begin(), loaders_.end(), [](const auto& t) { return !t; }), loaders_.end());
    loaders_.push_back(thread);
    thread->start(speculative ? QThread::LowPriority : QThread::InheritPriority);
}

void MainWindow::stopLoaders() {
    clearBrowseCache();
    if (progress_) progress_->cancel = true;
    for (auto& [path, job] : refJobs_) job.progress->cancel = true;
    for (const auto& thread : loaders_)
        if (thread) thread->wait();
}

void MainWindow::setBtnIcon(QToolButton* b, const QString& name) {
    iconButtons_.emplace_back(b, name);
    // Only this button's icon; refreshIcons redraws all of them when the theme changes.
    const QColor fg = dark_ ? QColor(0xe6, 0xe6, 0xe6) : QColor(0x22, 0x22, 0x22);
    b->setIcon(tablerIcon(name, name == "update" ? QColor("#16a34a") : fg, Qt::white, 20, devicePixelRatioF()));
}

void MainWindow::refreshIcons() {
    const QColor fg = dark_ ? QColor(0xe6, 0xe6, 0xe6) : QColor(0x22, 0x22, 0x22);
    for (auto& [b, name] : iconButtons_)
        b->setIcon(tablerIcon(name, name == "update" ? QColor("#16a34a") : fg, Qt::white, 20, devicePixelRatioF()));
    if (treeBtn_) treeBtn_->setIcon(tablerIcon(treeBtn_->isChecked() ? "arrow-bar-left" : "arrow-bar-right", fg, fg, 18,
                                               devicePixelRatioF()));
    updateWindowControls();
    updateBrand();
    if (infoPanel_) infoPanel_->refresh();  // its colours follow the theme
    tree_->themeChanged();
}

void MainWindow::updateBrand() {
    if (!brandLabel_) return;
    const QString blue = dark_ ? "#2f9bff" : "#0a7ae0";
    QString html = QString("CAD<span style=\"color:%1\">scout</span>").arg(blue);
    brandLabel_->setText(html);
}

void MainWindow::setStatus(const QString& text) {
    statusText_ = text;
    status_->setToolTip(text);
    status_->setText(QFontMetrics(status_->font()).elidedText(statusText_, Qt::ElideRight, std::max(50, width() - 40)));
}

void MainWindow::showTree() {
    if (treeBtn_->isEnabled()) treeBtn_->setChecked(true);
}


void MainWindow::setTreeOpen(bool open) {
    tree_->setVisible(open);
    layoutTree();
    QSettings().setValue("tree/visible", open);
    refreshIcons();
}

void MainWindow::layoutTree() {
    if (!cube_ || !treeBtn_) return;  // the window is still being built
    // Only as tall as its rows, so everything below it belongs to the view; the view cube keeps its corner.
    const int w = std::clamp(treeWidth_, 180, std::max(180, viewport_->width() * 2 / 3));
    const int room = std::max(60, viewport_->height() - cube_->height() - 16);
    tree_->setGeometry(0, 4, w, std::min(tree_->contentHeight(), room));
    const bool open = !tree_->isHidden();
    treeGrip_->setVisible(open);
    treeGrip_->setGeometry(w - 1, tree_->y(), 7, tree_->height());
    treeBtn_->move(open ? w + 8 : 0, 8);
    tree_->raise();
    treeGrip_->raise();
    treeBtn_->raise();
}

void MainWindow::setupTree() {
    connect(tree_, &PartsTree::contentHeightChanged, this, &MainWindow::layoutTree);
    connect(tree_, &PartsTree::selectionEdited, this, [this] { applyTreeSelection(true); });
    connect(tree_, &PartsTree::partsVisibility, this,
            [this](const std::vector<int>& parts, bool show) { viewport_->setPartsHidden(parts, !show); });
    connect(viewport_, &Viewport::partStatesChanged, this, [this] { tree_->setPartStates(viewport_->partStates()); });
    connect(tree_, &PartsTree::backgroundVisibility, this, [this](const QStringList& paths, bool show) {
        editBackground(paths, [show](BackgroundPart& p) { p.visible = show; });
        if (show && !viewport_->backgroundVisible()) setBackgroundShown(true);  // all were switched off with B
    });
    connect(tree_, &PartsTree::allBackgroundVisibility, this, &MainWindow::setBackgroundShown);
    connect(tree_, &PartsTree::menuRequested, this, &MainWindow::showTreeMenu);
    connect(tree_, &PartsTree::addBackgroundRequested, this, &MainWindow::addBackgroundFiles, Qt::QueuedConnection);
    connect(tree_, &PartsTree::renameGroupRequested, this, &MainWindow::renameGroup, Qt::QueuedConnection);
    // Clicks on background parts in the view (where the open model is not hit).
    connect(viewport_, &Viewport::backgroundClicked, this, [this](int index) {
        const QString path = shownRefs_.value(index);
        if (tree_->onlyBackgroundSelected(path)) tree_->selectPart(-1);  // a second click takes the highlight away again
        else tree_->selectBackground(path);
        applyTreeSelection(true);
    });
    connect(viewport_, &Viewport::addClicked, this, [this](int part, int background) {
        if (part >= 0) tree_->selectPart(part, true);
        else tree_->selectBackground(shownRefs_.value(background), true);
        applyTreeSelection(true);
    });
    connect(viewport_, &Viewport::backgroundContextRequested, this, [this](int index, const QPoint& pos) {
        const QString path = shownRefs_.value(index);
        if (!tree_->picked().background.count(path)) {  // a right click on a selected part keeps the selection
            tree_->selectBackground(path);
            applyTreeSelection(true);
            viewport_->repaint();  // now, before the menu opens and blocks
        }
        showTreeMenu(PartsTree::Background, viewport_->mapToGlobal(pos));
    });
}

void MainWindow::updateBackgroundTree() {
    std::vector<PartsTree::BackgroundRow> rows;
    for (const BackgroundPart& p : loadBackgroundParts()) {
        const auto it = refModels_.find(p.path);
        rows.push_back({p.path, p.group, p.visible, refJobs_.count(p.path) > 0, it != refModels_.end() ? it->second : nullptr});
    }
    tree_->setBackground(rows, viewport_->backgroundVisible());
    applyTreeSelection(false);  // the rows were made again: what is still selected stays highlighted
}

void MainWindow::showPartStatus(int part) {
    if (!model_ || loading_) return;
    if (part < 0 || size_t(part) >= model_->parts.size()) {
        setStatus(info_);
        return;
    }
    // A clicked part shows its own size, not the size of the whole model.
    const QString name = QString::fromStdString(model_->parts[size_t(part)].name), size = partSizeText(size_t(part));
    setStatus((name.isEmpty() ? QString() : name + "  ·  ") + infoBase_ + (size.isEmpty() ? QString() : "  ·  " + size));
}

void MainWindow::applyTreeSelection(bool status) {
    const PartsTree::Picked picked = tree_->picked();
    std::vector<Viewport::RefSelection> refs;
    for (const auto& [path, parts] : picked.background) {
        const auto it = refModels_.find(path);
        if (it != refModels_.end()) refs.push_back({it->second, parts});
    }
    viewport_->setSelection(picked.parts, refs);
    if (!status || loading_) return;
    if (popup_) popup_->hide();
    const size_t parts = picked.parts.size(), background = picked.background.size();
    if (background == 0 && parts <= 1) {
        if (model_) showPartStatus(parts == 1 ? picked.parts[0] : -1);
        else setStatus(tx("Ready"));
        return;
    }
    QStringList text;
    if (!tree_->pickedName().isEmpty()) text << tree_->pickedName();
    if (parts > 0) text << plural((long long)parts, "1 part selected", "%1 parts selected");
    if (background > 0) text << plural((long long)background, "1 background part selected", "%1 background parts selected");
    setStatus(text.join("  ·  "));
}

void MainWindow::showTreeMenu(int kind, const QPoint& globalPos) {
    if (popup_) popup_->hide();
    const PartsTree::Picked picked = tree_->picked();
    const QString name = tree_->pickedName();
    if (kind == PartsTree::File || kind == PartsTree::Assembly || kind == PartsTree::PartRow) {
        const int n = int(picked.parts.size());
        if (n > 0) showModelPartsMenu(picked.parts, !name.isEmpty() ? name : tx("%1 parts").arg(n), globalPos);
        return;
    }
    if (kind == PartsTree::Group || kind == PartsTree::Background || kind == PartsTree::BackgroundSub) {
        QStringList paths;
        for (const auto& [path, parts] : picked.background) paths << path;
        if (paths.isEmpty()) return;
        // The menu always acts on whole background parts, also when a part inside one was clicked.
        const QString title = paths.size() > 1 && name.isEmpty() ? tx("%1 background parts").arg(paths.size())
                              : paths.size() == 1                ? QFileInfo(paths[0]).fileName()
                                                                 : name;
        showBackgroundMenu(paths, title, globalPos);
        return;
    }
    // The heading of the background parts, or the empty part of the tree.
    QMenu menu(this);
    iconMenu(menu);
    connect(menu.addAction(menuIcon("plus"), tx("Add Background Parts...")), &QAction::triggered, this,
            &MainWindow::addBackgroundFiles);
    if (!backgroundPartPaths().isEmpty()) {
        const bool on = viewport_->backgroundVisible();
        connect(menu.addAction(menuIcon(on ? "eye-off" : "eye"), on ? tx("Hide Background Parts") : tx("Show Background Parts")),
                &QAction::triggered, this, [this, on] { setBackgroundShown(!on); });
    }
    menu.addSeparator();
    connect(menu.addAction(menuIcon("settings"), tx("Settings...")), &QAction::triggered, this, &MainWindow::openSettings);
    menu.exec(globalPos);
}

// The first line of a menu: what it acts on.
static void addMenuTitle(QMenu& menu, const QString& title) {
    menu.addAction(QFontMetrics(menu.font()).elidedText(title, Qt::ElideMiddle, 260))->setEnabled(false);
    menu.addSeparator();
}

void MainWindow::showModelPartsMenu(const std::vector<int>& parts, const QString& title, const QPoint& globalPos) {
    if (!model_) return;
    QMenu menu(this);
    iconMenu(menu);
    addMenuTitle(menu, title);
    const auto& states = viewport_->partStates();
    auto count = [&](int state) {
        return std::count_if(parts.begin(), parts.end(), [&](int p) { return size_t(p) < states.size() && states[size_t(p)] == state; });
    };
    const auto hidden = count(1), glass = count(2), total = std::ptrdiff_t(parts.size());
    if (hidden < total)
        connect(menu.addAction(menuIcon("eye-off"), tx("Hide")), &QAction::triggered, this,
                [this, parts] { viewport_->setPartsHidden(parts, true); });
    if (hidden > 0)
        connect(menu.addAction(menuIcon("eye"), tx("Show")), &QAction::triggered, this,
                [this, parts] { viewport_->setPartsHidden(parts, false); });
    if (parts.size() < model_->parts.size())
        connect(menu.addAction(menuIcon("target"), tx("Show Only")), &QAction::triggered, this,
                [this, parts] { viewport_->showOnlyParts(parts); });
    if (hidden + glass < total)
        connect(menu.addAction(menuIcon("layers-intersect"), tx("Make Transparent")), &QAction::triggered, this,
                [this, parts] { viewport_->setPartsTransparent(parts, true); });
    if (glass > 0)
        connect(menu.addAction(menuIcon("cube"), tx("Make Solid")), &QAction::triggered, this,
                [this, parts] { viewport_->setPartsTransparent(parts, false); });
    menu.addSeparator();
    addShowAllActions(menu);
    menu.exec(globalPos);
}

void MainWindow::showBackgroundMenu(const QStringList& paths, const QString& title, const QPoint& globalPos) {
    std::vector<BackgroundPart> chosen;
    QStringList groups;           // the groups the chosen parts are in ("" = none)
    std::map<QString, int> size;  // parts per group, chosen or not
    for (const BackgroundPart& p : loadBackgroundParts()) {
        ++size[p.group];
        if (!paths.contains(p.path)) continue;
        chosen.push_back(p);
        if (!groups.contains(p.group)) groups << p.group;
    }
    if (chosen.empty()) return;
    const QString group = groups.size() == 1 ? groups[0] : QString();  // all chosen parts are in this group
    const bool wholeGroup = !group.isEmpty() && size[group] == int(chosen.size());
    auto all = [&](auto&& test) { return std::all_of(chosen.begin(), chosen.end(), test); };

    QMenu menu(this);
    iconMenu(menu);
    addMenuTitle(menu, title);
    const bool shown = viewport_->backgroundVisible();
    const bool allHidden = !shown || all([](const BackgroundPart& p) { return !p.visible; });
    connect(menu.addAction(menuIcon(allHidden ? "eye" : "eye-off"), allHidden ? tx("Show") : tx("Hide")), &QAction::triggered,
            this, [this, paths, allHidden] {
                editBackground(paths, [allHidden](BackgroundPart& p) { p.visible = allHidden; });
                if (allHidden) setBackgroundShown(true);
            });
    if (chosen.size() > 1 && !wholeGroup)
        connect(menu.addAction(menuIcon("folder"), tx("Group")), &QAction::triggered, this,
                [this, paths] { groupBackground(paths); });
    if (wholeGroup) {
        connect(menu.addAction(menuIcon("pencil"), tx("Rename Group...")), &QAction::triggered, this,
                [this, group] { renameGroup(group); });
    }
    if (!group.isEmpty())
        connect(menu.addAction(menuIcon("folder-open"), wholeGroup ? tx("Ungroup") : tx("Take Out of the Group")),
                &QAction::triggered, this,
                [this, paths] { editBackground(paths, [](BackgroundPart& p) { p.group.clear(); }); });
    menu.addSeparator();

    // Opacity and edges: the same values as in Settings > Background Part.
    QMenu* opacity = menu.addMenu(menuIcon("layers-intersect"), tx("Opacity"));
    iconMenu(*opacity);
    const int sharedOpacity = std::clamp(QSettings().value("background/opacity", 40).toInt(), 5, 100);
    auto addOpacity = [&](const QString& text, bool own, int percent) {
        const bool now = all([&](const BackgroundPart& p) { return p.ownOpacity == own && (!own || p.opacity == percent); });
        connect(opacity->addAction(now ? menuIcon("check") : QIcon(), text), &QAction::triggered, this,
                [this, paths, own, percent] {
                    editBackground(paths, [own, percent](BackgroundPart& p) {
                        p.ownOpacity = own;
                        if (own) p.opacity = percent;
                    });
                });
    };
    addOpacity(tx("Shared (%1 %)").arg(sharedOpacity), false, 0);
    opacity->addSeparator();
    for (int percent : {100, 80, 60, 40, 20, 10}) addOpacity(QString("%1 %").arg(percent), true, percent);
    const bool edges = all([](const BackgroundPart& p) { return p.edges; });
    connect(menu.addAction(edges ? menuIcon("check") : QIcon(), tx("Show Edges")), &QAction::triggered, this,
            [this, paths, edges] { editBackground(paths, [edges](BackgroundPart& p) { p.edges = !edges; }); });
    menu.addSeparator();
    connect(menu.addAction(menuIcon("minus"), tx("Remove from Background Parts")), &QAction::triggered, this, [this, paths] {
        std::vector<BackgroundPart> parts = loadBackgroundParts();
        parts.erase(std::remove_if(parts.begin(), parts.end(), [&](const BackgroundPart& p) { return paths.contains(p.path); }),
                    parts.end());
        saveBackgroundParts(parts);
        loadBackgrounds();
    });
    menu.exec(globalPos);
}

void MainWindow::editBackground(const QStringList& paths, const std::function<void(BackgroundPart&)>& change) {
    std::vector<BackgroundPart> parts = loadBackgroundParts();
    for (BackgroundPart& p : parts)
        if (paths.contains(p.path)) change(p);
    saveBackgroundParts(parts);
    showBackgrounds();
}

void MainWindow::setBackgroundShown(bool on) {
    viewport_->setBackgroundVisible(on);
    QSettings().setValue("background/visible", on);
    updateHint();
    updateBackgroundTree();
}

void MainWindow::groupBackground(const QStringList& paths) {
    // Adding parts to a group that is chosen as a whole keeps that group; otherwise a new one with a free name.
    std::map<QString, int> size, chosen;
    for (const BackgroundPart& p : loadBackgroundParts()) {
        ++size[p.group];
        if (paths.contains(p.path)) ++chosen[p.group];
    }
    QString name;
    for (const auto& [group, n] : chosen)
        if (name.isEmpty() && !group.isEmpty() && n == size[group]) name = group;
    for (int i = 1; name.isEmpty(); ++i)
        if (!size.count(tx("Group %1").arg(i))) name = tx("Group %1").arg(i);
    editBackground(paths, [&](BackgroundPart& p) { p.group = name; });
    tree_->selectBackground(paths.value(0));
    applyTreeSelection(true);
    flashStatus(tx("%1 background parts grouped as \"%2\". Double-click the group to rename it.").arg(paths.size()).arg(name));
}

void MainWindow::renameGroup(const QString& group) {
    QInputDialog dialog(this);
    dialog.setWindowTitle(tx("Rename Group"));
    dialog.setLabelText(tx("Name of the group:"));
    dialog.setTextValue(group);
    dialog.resize(360, dialog.sizeHint().height());
    if (dialog.exec() != QDialog::Accepted) return;
    const QString name = dialog.textValue().trimmed();
    if (name.isEmpty() || name == group) return;
    QStringList paths;
    for (const BackgroundPart& p : loadBackgroundParts()) {
        if (p.group == group) paths << p.path;
        if (p.group == name) {  // two groups with one name would become one
            flashStatus(tx("There is already a group called \"%1\"").arg(name));
            return;
        }
    }
    editBackground(paths, [&](BackgroundPart& p) { p.group = name; });
    tree_->selectBackground(paths.value(0));
    applyTreeSelection(true);
}

void MainWindow::addBackgroundFiles() {
    std::vector<BackgroundPart> parts = loadBackgroundParts();
    const QString last = !parts.empty() ? parts.back().path : currentFile_;
    const QString dir = last.isEmpty() ? QSettings().value("lastDir").toString() : QFileInfo(last).absolutePath();
    const QStringList files = QFileDialog::getOpenFileNames(
        this, tx("Add Background Parts"), dir,
        tx("3D Models") + " (" + modelFilterPatterns() + ");;" + tx("All Files") + " (*.*)");
    bool added = false;
    for (const QString& file : files) {
        const QString path = QFileInfo(file).absoluteFilePath();
        if (std::any_of(parts.begin(), parts.end(),
                        [&](const BackgroundPart& p) { return p.path.compare(path, Qt::CaseInsensitive) == 0; }))
            continue;
        BackgroundPart part;
        part.path = path;
        parts.push_back(part);
        added = true;
    }
    if (!added) return;
    saveBackgroundParts(parts);
    viewport_->setBackgroundVisible(true);
    QSettings().setValue("background/visible", true);
    loadBackgrounds();
}
void MainWindow::layoutOverlays() {
    const int w = viewport_->width(), h = viewport_->height();

    layoutTree();

    cube_->move(4, h - cube_->height() - 4);
    cube_->raise();
    homePanel_->adjustSize();
    // The open info panel covers the right side of the view: the corner buttons and the loading card move left of it.
    const int panelW = infoPanel_ && infoPanel_->isVisible() ? std::clamp(w - 60, 220, 400) : 0;
    homePanel_->move(std::max(10, w - panelW - homePanel_->width() - 10), h - homePanel_->height() - 10);
    homePanel_->raise();
    if (sectionCard_) {
        sectionCard_->adjustSize();
        sectionCard_->move(std::max(10, w - panelW - sectionCard_->width() - 10),
                           homePanel_->y() - sectionCard_->height() - 8);
        sectionCard_->raise();
    }

    if (loadCard_) {
        loadCard_->adjustSize();
        loadCard_->move(std::max(0, (w - panelW - loadCard_->width()) / 2), h - loadCard_->height() - 28);
        loadCard_->raise();
    }

    if (infoPanel_ && infoTab_) {  // the panel covers the right side of the view; its tab sits on its left edge
        const int panelW = std::clamp(w - 60, 220, 400);
        infoPanel_->setGeometry(w - panelW, 0, panelW, h);
        infoTab_->move(infoTab_->isChecked() ? w - panelW - infoTab_->width() : w - infoTab_->width(), 14);
        if (infoPanel_->isVisible()) infoPanel_->raise();
        infoTab_->raise();
    }

    // Shorten the status text with "..." when it is wider than the window (the full text is in the tooltip).
    status_->setText(QFontMetrics(status_->font()).elidedText(statusText_, Qt::ElideRight, std::max(50, width() - 40)));

    hint_->setGeometry(0, 0, w, h);
}

bool MainWindow::eventFilter(QObject* obj, QEvent* e) {
    if (obj == viewport_ && e->type() == QEvent::Resize) layoutOverlays();
    if (obj == infoTab_ && e->type() == QEvent::Wheel) return true;  // the wheel over the info tab must not zoom the model
    if (obj == closeBtn_ && (e->type() == QEvent::Enter || e->type() == QEvent::Leave)) {
        closeHover_ = e->type() == QEvent::Enter;
        updateWindowControls();
    } else if (obj == toolbar_) {
        if (e->type() == QEvent::ContextMenu) {  // right-click on the empty part of the bar
            showBarMenu(static_cast<QContextMenuEvent*>(e)->globalPos());
            return true;
        }
        // The empty part of the toolbar acts as the title bar.
        auto* m = static_cast<QMouseEvent*>(e);
        switch (e->type()) {
        case QEvent::MouseButtonPress:
            dragPending_ = m->button() == Qt::LeftButton;
            break;
        case QEvent::MouseMove:
            if (dragPending_ && (m->buttons() & Qt::LeftButton) && windowHandle()) {
                dragPending_ = false;
                windowHandle()->startSystemMove();
            }
            break;
        case QEvent::MouseButtonRelease:
            dragPending_ = false;
            break;
        case QEvent::MouseButtonDblClick:
            dragPending_ = false;
            if (m->button() == Qt::LeftButton) toggleMaximized();
            return true;
        default:
            break;
        }
    }
    return QMainWindow::eventFilter(obj, e);
}

void MainWindow::buildWindowControls(QHBoxLayout* row, const QString& btnStyle) {
    // Same look and size as the Open / About / Settings buttons.
    auto make = [&](const QString& tip) {
        auto* b = new QToolButton(toolbar_);
        b->setToolTip(tip);
        b->setToolButtonStyle(Qt::ToolButtonIconOnly);
        b->setIconSize(QSize(20, 20));
        b->setFixedSize(46, 46);
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
        b->setStyleSheet(btnStyle);
        row->addWidget(b);
        return b;
    };
    minBtn_ = make(tx("Minimize"));
    maxBtn_ = make(tx("Maximize"));
    closeBtn_ = make(tx("Close"));
    closeBtn_->setStyleSheet(btnStyle + "QToolButton:hover{background:#e81123;}QToolButton:pressed{background:#b50e1c;}");
    minBtn_->setIconSize(QSize(16, 16));
    maxBtn_->setIconSize(QSize(16, 16));
    closeBtn_->installEventFilter(this);
    connect(minBtn_, &QToolButton::clicked, this, &QWidget::showMinimized);
    connect(maxBtn_, &QToolButton::clicked, this, &MainWindow::toggleMaximized);
    connect(closeBtn_, &QToolButton::clicked, this, &QWidget::close);
    toolbar_->installEventFilter(this);

    // Edges first, then corners so the corners win where they overlap.
    const struct { Qt::Edges edges; Qt::CursorShape cursor; } defs[] = {
        {Qt::LeftEdge, Qt::SizeHorCursor},
        {Qt::RightEdge, Qt::SizeHorCursor},
        {Qt::TopEdge, Qt::SizeVerCursor},
        {Qt::BottomEdge, Qt::SizeVerCursor},
        {Qt::TopEdge | Qt::LeftEdge, Qt::SizeFDiagCursor},
        {Qt::BottomEdge | Qt::RightEdge, Qt::SizeFDiagCursor},
        {Qt::TopEdge | Qt::RightEdge, Qt::SizeBDiagCursor},
        {Qt::BottomEdge | Qt::LeftEdge, Qt::SizeBDiagCursor},
    };
    for (const auto& d : defs) grips_.push_back(new ResizeGrip(this, d.edges, d.cursor));
    updateWindowControls();
    layoutResizeGrips();
}

void MainWindow::updateWindowControls() {
    if (!closeBtn_) return;
    const QColor fg = dark_ ? QColor(0xe6, 0xe6, 0xe6) : QColor(0x22, 0x22, 0x22);
    const qreal dpr = devicePixelRatioF();
    minBtn_->setIcon(tablerIcon("minus", fg, fg, 16, dpr));
    maxBtn_->setIcon(tablerIcon(isMaximized() ? "copy" : "square", fg, fg, 16, dpr));
    maxBtn_->setToolTip(isMaximized() ? tx("Restore") : tx("Maximize"));
    const QColor closeFg = closeHover_ ? QColor(Qt::white) : fg;
    closeBtn_->setIcon(tablerIcon("x", closeFg, closeFg, 20, dpr));
}

void MainWindow::layoutResizeGrips() {
    if (grips_.size() != 8) return;
    const int t = 5, c = 10, w = width(), h = height();
    const bool active = !isMaximized() && !isFullScreen();
    const QRect rects[8] = {
        {0, c, t, h - 2 * c}, {w - t, c, t, h - 2 * c}, {c, 0, w - 2 * c, t}, {c, h - t, w - 2 * c, t},
        {0, 0, c, c}, {w - c, h - c, c, c}, {w - c, 0, c, c}, {0, h - c, c, c},
    };
    for (size_t i = 0; i < 8; ++i) {
        grips_[i]->setGeometry(rects[i]);
        grips_[i]->setVisible(active);
        if (active) grips_[i]->raise();
    }
}

void MainWindow::toggleMaximized() {
    if (isMaximized()) showNormal();
    else showMaximized();
}

void MainWindow::resizeEvent(QResizeEvent* e) {
    QMainWindow::resizeEvent(e);
    layoutResizeGrips();
}

bool MainWindow::event(QEvent* e) {
    // Moved to (or opened on) a monitor with another display scale: draw the icons again at the new sharpness.
    if (e->type() == QEvent::DevicePixelRatioChange) refreshIcons();
    const bool result = QMainWindow::event(e);
    // Windows' own snapping (drag to the top edge to maximize, to a side for half the screen); set again whenever the native
    // window is (re)created or shown, because Qt rebuilds the style on some changes.
    if ((e->type() == QEvent::WinIdChange || e->type() == QEvent::Show) && testAttribute(Qt::WA_WState_Created))
        WindowsIntegration::allowSnapping(quintptr(winId()));
    return result;
}

void MainWindow::changeEvent(QEvent* e) {
    QMainWindow::changeEvent(e);
    if (e->type() == QEvent::WindowStateChange) {
        updateWindowControls();
        layoutResizeGrips();
    }
}

void MainWindow::openDialog() {
    if (loading_) {
        setStatus(tx("Still loading %1 - please wait until it has finished.").arg(QFileInfo(currentFile_).fileName()));
        return;
    }
    const QString path = askForModel();
    if (!path.isEmpty()) openFile(path);
}

QString MainWindow::askForModel() {
    QSettings s;
    const QString dir = s.value("lastDir").toString();
    const QString zipPattern = " *.zip";
    const QString zipFilter = tx("ZIP Files") + " (*.zip);;";
    const QString title = tx("Open 3D Model"), models = tx("3D Models"), all = tx("All Files");
    const QString path = QFileDialog::getOpenFileName(
        this, title, dir,
        models + " (" + modelFilterPatterns() + zipPattern + ");;"
        "STEP (*.stp *.step);;IGES (*.igs *.iges);;BREP (*.brep);;STL (*.stl);;OBJ (*.obj);;PLY (*.ply);;"
        "VRML (*.wrl *.vrml);;glTF (*.gltf *.glb);;3MF (*.3mf);;DXF (*.dxf);;" + zipFilter + all + " (*.*)");
    if (!path.isEmpty()) s.setValue("lastDir", QFileInfo(path).absolutePath());
    return path;
}

void MainWindow::openAbout() {
    AboutDialog dlg(this);
    dlg.exec();
}

void MainWindow::openSettings() {
    clearBrowseCache();
    SettingsDialog dlg(viewport_->controls(), QSettings().value("mesh/quality", 1).toInt(), viewport_->plateSettings(),
                       this);
    const int result = dlg.exec();
    if (dlg.uninstallRequested()) {
        uninstall();
        return;
    }
    if (result == QDialog::Accepted) {
        const Controls c = dlg.controls();
        c.save();
        viewport_->setControls(c);
        QSettings().setValue("mesh/quality", dlg.meshQuality());
        ModelCache::setEnabled(dlg.cacheEnabled());
        ModelCache::setLimitMegabytes(dlg.cacheLimitMegabytes());
        ModelCache::setMinLoadSeconds(dlg.cacheMinSeconds());
        arrowKeys_ = dlg.browseWithArrows();
        QSettings().setValue("browse/arrowKeys", arrowKeys_);
        autoReload_ = dlg.autoReload();
        QSettings().setValue("browse/autoReload", autoReload_);
        keepCameraBrowse_ = dlg.keepCameraWhenBrowsing();
        QSettings().setValue("browse/keepCamera", keepCameraBrowse_);
        saveBackgroundParts(dlg.backgroundParts());
        QSettings().setValue("background/opacity", dlg.backgroundOpacity());
        QSettings().setValue("background/visible", dlg.backgroundVisible());
        viewport_->setBackgroundOpacity(float(dlg.backgroundOpacity()) / 100.f);
        viewport_->setBackgroundVisible(dlg.backgroundVisible());
        loadBackgrounds();  // also updates the hint  // added / removed parts, or all of them after a change of the mesh quality
        QSettings().setValue("windows/explorerMenu", dlg.explorerMenu());
        QSettings().setValue("windows/startMenu", dlg.startMenu());
        WindowsIntegration::apply(dlg.explorerMenu(), dlg.startMenu());
        inches_ = dlg.useInches();
        QSettings().setValue("display/inches", inches_);
        QSettings().setValue("view/perspective", dlg.perspective());
        viewport_->setPerspectiveEnabled(dlg.perspective());
        if (model_ && !loading_) {  // the unit of the size in the status bar may have changed
            updateOverallInfo();
            showPartStatus(viewport_->selectedPart());  // a selected part shows its own name and size again
        }
        const PlateSettings plate = dlg.plateSettings();
        plate.save();
        viewport_->setPlateSettings(plate);
    }
    if (model_ && !loading_) browseTimer_.start();
}

void MainWindow::uninstall() {
    // Stop every load first, so nothing writes into the cache while it is deleted.
    uninstalling_ = true;
    QApplication::setOverrideCursor(Qt::BusyCursor);
    stopLoaders();
    const bool filesScheduled = WindowsIntegration::uninstall();
    QApplication::restoreOverrideCursor();
    QMessageBox::information(
        this, tx("Uninstall CADscout"),
        filesScheduled ? tx("CADscout was removed. Its program folder is deleted a moment after it closes.")
                       : tx("CADscout's settings, cache and Windows entries were removed. This copy has no list of its "
                            "files, so please delete the program folder yourself:\n%1").arg(WindowsIntegration::programFolder()));
    QApplication::quit();
}

void MainWindow::closeEvent(QCloseEvent* e) {
    if (!uninstalling_) {
        QSettings().setValue("window/geometry", saveGeometry());
        QSettings().setValue("tree/width", treeWidth_);
    }
    QMainWindow::closeEvent(e);
}

QString MainWindow::sizeText(float x, float y, float z) const {
    // Inches only where the file's unit is known to be millimetres; other files have no unit and are shown as they are.
    const bool inch = inches_ && !sizeUnit_.isEmpty();
    const float k = inch ? 1.f / 25.4f : 1.f;
    auto number = [inch](float v) {
        return QString::number(v, 'f', inch ? (v >= 100.f ? 1 : 2) : (v >= 100.f ? 0 : v >= 10.f ? 1 : 2));
    };
    return QString("%1 × %2 × %3%4").arg(number(x * k), number(y * k), number(z * k), inch ? QString(" in") : sizeUnit_);
}

void MainWindow::updateOverallInfo() {
    info_ = infoBase_;
    // With several print plates the box around everything belongs to no part, so only a clicked part shows a size.
    if (model_ && model_->plates.size() <= 1)
        info_ += "  ·  " + sizeText(model_->boundsMax[0] - model_->boundsMin[0], model_->boundsMax[1] - model_->boundsMin[1],
                                    model_->boundsMax[2] - model_->boundsMin[2]);
    if (!loading_) setStatus(info_);
}

void MainWindow::flashStatus(const QString& text) {
    const QString before = statusText_;
    setStatus(text);
    QTimer::singleShot(2500, this, [this, text, before] {
        if (statusText_ == text) setStatus(before);
    });
}

void MainWindow::copyImage() {
    if (!viewport_->hasModel()) {
        flashStatus(tx("Open a model first, then copy its view."));
        return;
    }
    if (model_ && !model_->parts.empty() && viewport_->hiddenCount() >= int(model_->parts.size())) {
        flashStatus(tx("All parts are hidden, so there is nothing to copy."));
        return;
    }
    QApplication::setOverrideCursor(Qt::BusyCursor);  // a big picture takes a moment to prepare
    bool nothingVisible = false;
    const QImage image = viewport_->grabTransparentImage(3, &nothingVisible);
    const bool copied = !image.isNull() && ClipboardImage::copy(image, reinterpret_cast<void*>(winId()));
    QApplication::restoreOverrideCursor();
    if (nothingVisible) {
        flashStatus(tx("Nothing of the model is in the view, so there is nothing to copy. Press F to fit the model."));
        return;
    }
    if (!copied) {
        flashStatus(tx("Could not copy the picture to the clipboard."));
        return;
    }
    flashStatus(tx("View copied as a picture (%1 × %2, transparent background)").arg(image.width()).arg(image.height()));
}

void MainWindow::reloadFile() {
    if (currentFile_.isEmpty() || loading_) return;
    keepViewNext_ = true;
    openFile(currentFile_);
}

void MainWindow::scheduleReload() {
    if (autoReload_) reloadTimer_.start(800);
}

// Called a moment after the file changed. A program that saves a big file writes it in pieces (or replaces it), so the
// size and time must stay the same between two checks before the file is read again.
void MainWindow::checkReload() {
    if (!autoReload_ || currentFile_.isEmpty()) return;
    const QFileInfo fi(currentFile_);
    if (!fi.exists()) {  // being replaced: wait for the new file (slowly after ~16 s, but never give up)
        reloadTimer_.start(++missingChecks_ < 20 ? 800 : 5000);
        return;
    }
    missingChecks_ = 0;
    reloadTimer_.setInterval(800);
    if (!watcher_.files().contains(currentFile_)) watcher_.addPath(currentFile_);  // replaced files lose their watch
    if (fi.size() == loadedSize_ && fi.lastModified() == loadedTime_) return;
    if (loading_ || fi.size() != seenSize_ || fi.lastModified() != seenTime_) {
        seenSize_ = fi.size();
        seenTime_ = fi.lastModified();
        reloadTimer_.start();
        return;
    }
    reloadFile();
}

void MainWindow::showInFolder() {
    if (currentFile_.isEmpty()) return;
    QProcess::startDetached("explorer.exe", {"/select,", QDir::toNativeSeparators(currentFile_)});
}

// Menus with icons: the same space left of the icon as right of the text, and a short gap between icon and text.
void MainWindow::iconMenu(QMenu& menu) {
    roundMenu(menu);
    menu.setStyleSheet("QMenu::item{padding:8px 10px 8px 8px;}QMenu::icon{padding-left:14px;}");
}

QIcon MainWindow::menuIcon(const char* name) const {
    const QColor fg = dark_ ? QColor(0xe6, 0xe6, 0xe6) : QColor(0x22, 0x22, 0x22);
    return tablerIcon(name, fg, fg, 16, devicePixelRatioF());
}

void MainWindow::showBarMenu(const QPoint& globalPos) {
    QMenu menu(this);
    iconMenu(menu);
    const bool hasFile = !currentFile_.isEmpty();
    auto add = [&](const char* icon, const QString& text, bool enabled, auto slot) {
        QAction* a = menu.addAction(menuIcon(icon), text);
        a->setEnabled(enabled);
        connect(a, &QAction::triggered, this, slot);
    };
    add("refresh", tx("Reload File"), hasFile && !loading_, [this] { reloadFile(); });
    add("folder", tx("Show in Folder"), hasFile, [this] { showInFolder(); });
    add("clipboard", tx("Copy File Path"), hasFile, [this] {
        QGuiApplication::clipboard()->setText(QDir::toNativeSeparators(currentFile_));
        flashStatus(tx("File path copied"));
    });
    menu.addSeparator();
    add("camera", tx("Snapshot"), viewport_->hasModel(), [this] { copyImage(); });
    // A model inside a zip is only an unpacked temporary copy, so it cannot be the background part.
    add("layers-intersect", tx("Add as Background Part"), hasFile && zipEntry_.isEmpty() && viewport_->hasModel(),
        [this] { useAsBackground(); });
    menu.addSeparator();
    add("app-window", tx("Open in New Window"), true, [this] { newWindow(); });
    menu.exec(globalPos);
}

void MainWindow::newWindow() {
    const QString path = askForModel();
    if (path.isEmpty()) return;
    // A second program window with its own model, slightly offset so it does not hide this one (see main.cpp).
    if (!QProcess::startDetached(QCoreApplication::applicationFilePath(), {"--new-window", path}))
        QMessageBox::warning(this, "CADscout", tx("The new window could not be started."));
}

QString MainWindow::partSizeText(size_t part) const {
    if (!model_ || part >= model_->parts.size()) return {};
    constexpr float kInf = std::numeric_limits<float>::infinity();
    float lo[3] = {kInf, kInf, kInf}, hi[3] = {-kInf, -kInf, -kInf};
    for (const PartRange& r : model_->parts[part].ranges) {
        if (r.batch < 0 || size_t(r.batch) >= model_->batches.size()) continue;
        const MeshBatch& b = model_->batches[size_t(r.batch)];
        for (uint32_t i = r.start; i < r.start + r.count && i < b.indices.size(); ++i) {
            const float* v = &b.vertices[size_t(b.indices[i]) * 6];
            for (int k = 0; k < 3; ++k) {
                lo[k] = std::min(lo[k], v[k]);
                hi[k] = std::max(hi[k], v[k]);
            }
        }
    }
    if (lo[0] > hi[0]) return {};  // no triangles (for example a line-only part)
    return sizeText(hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]);
}

void MainWindow::showPartMenu(int part, const QPoint& pos) {
    if (!model_) return;
    if (popup_) popup_->hide();
    QMenu menu(this);
    iconMenu(menu);
    auto icon = [this](const char* name) { return menuIcon(name); };
    if (part >= 0 && size_t(part) < model_->parts.size()) {
        viewport_->selectPart(part);  // highlight the part the menu is about (as a left click would)
        viewport_->repaint();         // now, before the menu opens and blocks
        const QString name = QString::fromStdString(model_->parts[size_t(part)].name);
        connect(menu.addAction(icon("eye-off"), tx("Hide")), &QAction::triggered, this, [this, part, name] {
            viewport_->setPartHidden(part, true);
            flashStatus(tx("Hidden: %1. The eye in the parts tree or \"Show All\" (right-click) brings it back.").arg(name));
        });
        if (model_->parts.size() > 1) {
            connect(menu.addAction(icon("target"), tx("Show Only")), &QAction::triggered, this,
                    [this, part] { viewport_->showOnlyPart(part); });
            // Transparent parts are only reached where nothing solid is behind them (see Viewport::mouseReleaseEvent).
            const bool on = !viewport_->partTransparent(part);
            connect(menu.addAction(icon(on ? "layers-intersect" : "cube"), on ? tx("Make Transparent") : tx("Make Solid")),
                    &QAction::triggered, this, [this, part, on] {
                        viewport_->setPartTransparent(part, on);
                        if (on)
                            flashStatus(tx("Transparent parts cannot be clicked: the parts behind them can. Right-click and "
                                           "choose \"Make All Solid\" to undo."));
                    });
        }
        menu.addSeparator();
    }
    addShowAllActions(menu);
    menu.exec(viewport_->mapToGlobal(pos));
}

void MainWindow::addShowAllActions(QMenu& menu) {
    const int hidden = viewport_->hiddenCount();
    QAction* all = menu.addAction(menuIcon("eye"), hidden > 0 ? tx("Show All (%1 hidden)").arg(hidden) : tx("Show All"));
    all->setEnabled(hidden > 0);
    connect(all, &QAction::triggered, this, [this] { viewport_->showAllParts(); });
    const int clear = viewport_->transparentCount();
    if (clear > 0)
        connect(menu.addAction(menuIcon("cube"), tx("Make All Solid (%1 transparent)").arg(clear)), &QAction::triggered, this,
                [this] { viewport_->makeAllSolid(); });
}

void MainWindow::updateLoadCard() {
    if (!loading_ || !progress_) return;
    if (loadCard_->isHidden() && loadClock_.elapsed() > 500) {  // small files load before the card would flash
        loadCard_->show();
        layoutOverlays();
    }
    static const char* const stages[] = {"Reading the file", "Translating the model", "Repairing the parts",
                                         "Meshing the surfaces", "Preparing the view"};
    const int stage = std::clamp(progress_->stage.load(), 0, 4);
    const float fraction = progress_->fraction.load();
    const bool known = fraction > 0.001f;
    QString text;
    if (progress_->cancel.load()) {
        text = tx("Cancelling...");
    } else {
        text = tx(stages[stage]) + "...";
        if (known) text += QString("   %1 %").arg(int(fraction * 100.f));
    }
    loadText_->setText(text);
    static_cast<ProgressStrip*>(loadBar_)->setValue(known ? fraction : -1.f);
}

void MainWindow::cancelLoad() {
    if (!loading_ || !progress_) return;
    progress_->cancel = true;
    cancelBtn_->setEnabled(false);
    updateLoadCard();
}

// Navigation and preloading use exactly the same order, including wraparound and deleted files.
namespace {
class FolderOrder {
public:
    explicit FolderOrder(const QString& from) : dir_(QFileInfo(from).absoluteDir()) {
        const QString file = QFileInfo(from).fileName();
        QStringList filters;
        for (const QString& e : modelExtensions()) filters << "*." + e;
        names_ = dir_.entryList(filters, QDir::Files, QDir::Unsorted);
        QCollator collator;
        collator.setNumericMode(true);
        collator.setCaseSensitivity(Qt::CaseInsensitive);
        std::sort(names_.begin(), names_.end(), collator);
        for (int i = 0; i < names_.size(); ++i) {
            if (names_[i].compare(file, Qt::CaseInsensitive) == 0) {
                current_ = i;
                return;
            }
        }
        // If the original disappeared, start at its insertion point.
        while (after_ < names_.size() && collator.compare(names_[after_], file) < 0) ++after_;
    }

    QString at(int step) const {
        const int n = int(names_.size());
        if (!n) return {};
        const int base = current_ >= 0 ? current_ : after_ - (step > 0 ? 1 : 0);
        const int index = ((base + step) % n + n) % n;
        return index == current_ ? QString() : dir_.filePath(names_[index]);
    }

private:
    QDir dir_;
    QStringList names_;
    int current_ = -1, after_ = 0;
};
}  // namespace

void MainWindow::browseFolder(int step) {
    const QString from = browseFrom_.isEmpty() ? currentFile_ : browseFrom_;
    if (from.isEmpty() || !arrowKeys_ || uninstalling_) return;
    if (loading_) {
        // Combine rapid presses so a busy reader can jump straight to the requested version.
        pendingSteps_ += step;
        return;
    }
    const QString path = FolderOrder(from).at(step);
    if (!path.isEmpty()) openFile(path, step);
}

// The worker publishes the result once. Only a foreground loader (never the UI) waits for it.
struct MainWindow::BrowseModel {
    QString path;
    qint64 size;
    QDateTime modified;
    MeshQuality quality;
    std::shared_ptr<LoadProgress> progress = std::make_shared<LoadProgress>();
    std::shared_ptr<Model> model;
    bool fresh = false;
    QSemaphore ready;

    BrowseModel(QString file, qint64 bytes, QDateTime time, MeshQuality q)
        : path(std::move(file)), size(bytes), modified(time), quality(q) {}

    bool matches(const QString& file, qint64 bytes, const QDateTime& time, MeshQuality q) const {
        return path == file && size == bytes && modified == time && quality == q;
    }
};

void MainWindow::cancelNeighbour() {
    if (preparing_) preparing_->progress->cancel = true;
    preparing_.reset();
}

void MainWindow::clearBrowseCache() {
    browseTimer_.stop();
    cancelNeighbour();
    neighbours_.clear();
    browseQueue_.clear();
    browseCache_.clear();
}

// Keep the closest neighbours first. Limit retained geometry independently of the disk cache.
void MainWindow::trimBrowseCache() {
    size_t remaining = 512 * 1024 * 1024;
    decltype(browseCache_) keep;
    for (const QString& path : neighbours_) {
        const auto it = browseCache_.find(path);
        if (it == browseCache_.end()) continue;
        const Model& m = *it->second->model;
        size_t bytes = m.edges.capacity() * sizeof(float) + m.edgeFacing.capacity() + m.parts.capacity() * sizeof(Part) + m.nodes.capacity() * sizeof(Node);
        for (const auto& batch : m.batches)
            bytes += batch.vertices.capacity() * sizeof(float) + batch.indices.capacity() * sizeof(uint32_t);
        for (const auto& part : m.parts) bytes += part.ranges.capacity() * sizeof(PartRange);
        if (bytes > remaining) continue;
        remaining -= bytes;
        keep.emplace(path, it->second);
    }
    browseCache_.swap(keep);
}

void MainWindow::refreshNeighbours() {
    if (loading_ || uninstalling_ || !model_) return;
    if (!arrowKeys_ || !screenshotPath_.isEmpty()) {
        clearBrowseCache();
        return;
    }
    const FolderOrder order(currentFile_);
    const int direction = browseStep_ < 0 ? -1 : 1;
    neighbours_.clear();
    browseQueue_.clear();
    for (int distance = 1; distance <= 3; ++distance) {
        for (int sign : {direction, -direction}) {
            const QString path = order.at(distance * sign);
            if (path.isEmpty() || neighbours_.contains(path)) continue;
            neighbours_.append(path);
            const QFileInfo info(path);
            const auto cached = browseCache_.find(path);
            if (cached != browseCache_.end()) {
                if (cached->second->matches(path, info.size(), info.lastModified(), shownQuality_)) continue;
                browseCache_.erase(cached);
            }
            if (WindowsIntegration::localFile(path)) browseQueue_.append(path);
        }
    }
    trimBrowseCache();
    if (preparing_) {
        const QFileInfo info(preparing_->path);
        if (!preparing_->matches(preparing_->path, info.size(), info.lastModified(), shownQuality_) ||
            !browseQueue_.removeOne(preparing_->path)) cancelNeighbour();
    }
    prepareNeighbour();
}

void MainWindow::prepareNeighbour() {
    if (loading_ || uninstalling_ || preparing_ || browseQueue_.isEmpty()) return;
    const QString path = browseQueue_.takeFirst();
    const QFileInfo info(path);
    auto job = std::make_shared<BrowseModel>(path, info.size(), info.lastModified(), shownQuality_);
    preparing_ = job;
    const bool cache = ModelCache::enabled();
    // Read one neighbour at a time. Reuse disk hits for any format. Only proactively parse
    // local STEP files, avoiding implicit reads of external textures or materials.
    QThread* thread = QThread::create([job, cache] {
        try {
            if (cache) job->model = ModelCache::load(job->path, int(job->quality));
            const QString ext = QFileInfo(job->path).suffix().toLower();
            if (!job->model && !job->progress->cancel && (ext == "stp" || ext == "step") &&
                job->size > 0 && job->size <= 128 * 1024 * 1024) {
                const auto lock = lockReading(*job->progress);
                if (!job->progress->cancel) {
                    job->model = loadModelFile(job->path.toUtf8().toStdString(), job->quality, job->progress.get());
                    job->fresh = true;
                }
            }
        } catch (...) {
            // Foreground opening will retry and report errors.
        }
        job->ready.release();
    });
    connect(thread, &QThread::finished, this, [this, job] {
        if (preparing_ != job) return;  // cancelled or taken over by the foreground loader
        preparing_.reset();
        if (job->model) {
            browseCache_[job->path] = job;
            trimBrowseCache();
        }
        prepareNeighbour();
    });
    startLoader(thread, true);
}

void MainWindow::loadBackgrounds() {
    const QStringList paths = backgroundPartPaths();
    const int quality = std::clamp(QSettings().value("mesh/quality", 1).toInt(), 0, 2);
    const bool all = quality != refQuality_;  // meshed with another quality: read every part again
    refQuality_ = quality;
    for (auto it = refModels_.begin(); it != refModels_.end();)
        it = all || !paths.contains(it->first) ? refModels_.erase(it) : std::next(it);
    for (auto it = refJobs_.begin(); it != refJobs_.end();) {
        if (all || !paths.contains(it->first)) {
            it->second.progress->cancel = true;  // its result is not wanted any more
            it = refJobs_.erase(it);
        } else {
            ++it;
        }
    }
    QStringList missing;
    for (const QString& path : paths) {
        if (refModels_.count(path) || refJobs_.count(path)) continue;
        if (QFileInfo::exists(path)) startBackgroundLoad(path, quality);
        else missing << QDir::toNativeSeparators(path);
    }
    showBackgrounds();
    if (!missing.isEmpty()) setStatus(tx("Background part not found: %1").arg(missing.join(", ")));
    if (refJobs_.empty()) ModelCache::keepBackgrounds(paths, quality);  // forget stored parts that left the list
}

void MainWindow::startBackgroundLoad(const QString& path, int quality) {
    auto progress = std::make_shared<LoadProgress>();
    const int id = ++refLoadId_;
    refJobs_[path] = {progress, id};
    QThread* t = QThread::create([this, path, quality, progress, id] {
        std::shared_ptr<Model> model;
        QString error;
        bool store = false;
        try {
            // The stored copy first: it is only CADscout's own file, so it does not wait for other files being read.
            model = ModelCache::loadBackground(path, quality, store);
            if (!model) {
                const auto lock = lockReading(*progress);
                model = loadModelFile(path.toUtf8().toStdString(), MeshQuality(quality), progress.get());
                store = true;
            }
        } catch (const LoadCancelled&) {
            return;  // removed from the list, or the window closes
        } catch (const std::exception& e) {
            error = QString::fromUtf8(e.what());
        } catch (...) {
            error = tx("Unknown error while reading the file.");
        }
        QMetaObject::invokeMethod(
            this, [this, model, path, error, id] { onBackgroundLoaded(model, path, error, id); }, Qt::QueuedConnection);
        if (store && model) {  // background parts are always stored, so the next start is quick
            try {
                ModelCache::storeBackground(path, quality, *model);
            } catch (...) {
            }
        }
    });
    startLoader(t);
}

void MainWindow::onBackgroundLoaded(std::shared_ptr<Model> model, const QString& path, const QString& error, int id) {
    if (uninstalling_) return;
    const auto job = refJobs_.find(path);
    if (job == refJobs_.end() || job->second.id != id) return;  // removed from the list, or read again meanwhile
    refJobs_.erase(job);
    const QString name = QFileInfo(path).fileName();
    if (!model) {
        setStatus(tx("Could not load the background part %1: %2").arg(name, error));
        updateBackgroundTree();
    } else {
        refModels_[path] = model;
        showBackgrounds();
        if (!viewport_->hasModel()) viewport_->fitToView();  // nothing else open: show the background parts
    }
    if (!refJobs_.empty()) return;
    ModelCache::keepBackgrounds(backgroundPartPaths(), refQuality_);
    if (!model || loading_) return;
    const int count = int(refModels_.size());
    if (!viewport_->backgroundVisible())
        flashStatus(tx("Background parts are hidden (press B to show them)"));
    else if (count == 1)
        flashStatus(tx("Background part: %1 (B shows / hides it)").arg(name));
    else
        flashStatus(tx("%1 background parts (B shows / hides them)").arg(count));
}

void MainWindow::showBackgrounds() {
    std::vector<Viewport::BackgroundShape> shapes;
    shownRefs_.clear();
    for (const BackgroundPart& p : loadBackgroundParts()) {
        const auto it = refModels_.find(p.path);
        if (it == refModels_.end() || !p.visible) continue;
        shapes.push_back({it->second, p.ownOpacity ? p.opacity / 100.f : -1.f, p.edges});
        shownRefs_ << p.path;
    }
    viewport_->setBackgroundModels(shapes);
    updateBackgroundTree();
    if (sectionBtn_ && sectionBtn_->isChecked() && !model_) updateSectionRange();
    updateHint();
}

void MainWindow::updateHint() {
    // "Drop a 3D model here": only on an empty view (not over the background parts, not while a file loads).
    hint_->setVisible(!loading_ && !viewport_->hasModel() && !(viewport_->hasBackground() && viewport_->backgroundVisible()));
}

void MainWindow::toggleBackground() {
    if (backgroundPartPaths().isEmpty()) {
        flashStatus(tx("No background part is set. Add one in the parts tree or in Settings > Background Part."));
        return;
    }
    const bool on = !viewport_->backgroundVisible();
    setBackgroundShown(on);
    flashStatus(on ? tx("Background parts shown") : tx("Background parts hidden"));
}

void MainWindow::useAsBackground() {
    if (currentFile_.isEmpty() || !zipEntry_.isEmpty()) return;
    const QString path = QFileInfo(currentFile_).absoluteFilePath();
    std::vector<BackgroundPart> parts = loadBackgroundParts();
    for (const BackgroundPart& p : parts) {
        if (QFileInfo(p.path).absoluteFilePath().compare(path, Qt::CaseInsensitive) == 0) {
            flashStatus(tx("%1 is already a background part").arg(QFileInfo(path).fileName()));
            return;
        }
    }
    BackgroundPart part;
    part.path = path;
    parts.push_back(part);
    saveBackgroundParts(parts);
    QSettings().setValue("background/visible", true);
    viewport_->setBackgroundVisible(true);
    loadBackgrounds();
}

void MainWindow::rememberRecent(const QString& path) {
    const QString clean = QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath());
    QSettings s;
    QStringList list = s.value("recentFiles").toStringList();
    list.removeIf([&](const QString& f) { return f.compare(clean, Qt::CaseInsensitive) == 0; });
    list.prepend(clean);
    while (list.size() > 8) list.removeLast();
    s.setValue("recentFiles", list);
}

// While a menu is open it holds the mouse, so the button that opened it never hears that the pointer left it: after a click
// elsewhere closes the menu the button would keep its "hover" colour. Forget the hover unless the pointer is still on it.
void MainWindow::clearStuckHover(QToolButton* b) {
    b->setDown(false);
    if (!b->rect().contains(b->mapFromGlobal(QCursor::pos()))) b->setAttribute(Qt::WA_UnderMouse, false);
    b->update();
}

void MainWindow::showRecentMenu() {
    // No disk access here (a recent file on an offline network drive would freeze the window): a missing file is
    // noticed when it is chosen (openRecent).
    const QStringList list = QSettings().value("recentFiles").toStringList();
    QMenu menu(this);
    roundMenu(menu);
    if (list.isEmpty()) menu.addAction(tx("No Recent Files"))->setEnabled(false);
    for (const QString& f : list) {
        QAction* a = menu.addAction(QFileInfo(f).fileName());
        a->setToolTip(f);
        connect(a, &QAction::triggered, this, [this, f] { openRecent(f); });
    }
    if (!list.isEmpty()) {
        menu.addSeparator();
        connect(menu.addAction(tx("Clear List")), &QAction::triggered, this, [] { QSettings().remove("recentFiles"); });
    }
    menu.setToolTipsVisible(true);
    menu.exec(recentBtn_->mapToGlobal(QPoint(0, recentBtn_->height())));
    clearStuckHover(recentBtn_);
}

void MainWindow::openRecent(const QString& path) {
    if (!QFileInfo::exists(path)) {
        QStringList list = QSettings().value("recentFiles").toStringList();
        list.removeAll(path);
        QSettings().setValue("recentFiles", list);
        QMessageBox::information(this, "CADscout", tx("This file no longer exists:\n%1").arg(path));
        return;
    }
    openFile(path);
}

QString MainWindow::chooseZipEntry(const QString& zipPath) {
    std::vector<std::string> exts;
    for (const QString& e : modelExtensions()) exts.push_back(e.toStdString());
    std::vector<std::string> names;
    try {
        names = zipModelEntries(zipPath.toUtf8().toStdString(), exts);
    } catch (const std::exception& e) {
        QMessageBox::warning(this, "CADscout", QString::fromUtf8(e.what()));
        return {};
    }
    if (names.empty()) {
        QMessageBox::information(this, "CADscout", tx("This zip file holds no model file that CADscout can open."));
        return {};
    }
    if (names.size() == 1) return QString::fromStdString(names.front());

    // Several models: let the user pick one from a menu in the middle of the view.
    QMenu menu(this);
    roundMenu(menu);
    menu.setToolTipsVisible(true);
    QAction* title = menu.addAction(tx("Open which model from %1?").arg(QFileInfo(zipPath).fileName()));
    title->setEnabled(false);
    menu.addSeparator();
    QString chosen;
    for (const std::string& n : names) {
        const QString full = QString::fromStdString(n);
        QAction* a = menu.addAction(QFileInfo(full).fileName());
        a->setToolTip(full);
        connect(a, &QAction::triggered, this, [&chosen, full] { chosen = full; });
    }
    const QSize hint = menu.sizeHint();
    const QPoint centre = viewport_->mapToGlobal(viewport_->rect().center());
    menu.exec(centre - QPoint(hint.width() / 2, std::min(hint.height(), viewport_->height()) / 2));
    return chosen;
}

namespace {
// Unpacks a model from a zip into a fixed folder per zip and model, so the model cache recognises it next time. The file
// gets the zip's time: when the zip is unchanged the copy already there is used. *skipped: side files (textures,
// materials) that could not be unpacked; kept in a small note file so a reused copy reports them too.
QString unpackZipModel(const QString& zipPath, const QString& entry, int* skipped) {
    *skipped = 0;
    const QFileInfo zipInfo(zipPath);
    const QByteArray key = QCryptographicHash::hash((zipInfo.absoluteFilePath().toLower() + '|' + entry).toUtf8(),
                                                    QCryptographicHash::Sha1).toHex().left(16);
    QDir root(QDir::tempPath() + "/CADscout/zip");
    // Old unpacked models are not needed any more: remove the ones not used for a week.
    for (const QFileInfo& d : root.entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot)) {
        if (d.baseName() == QString::fromLatin1(key) || d.lastModified().daysTo(QDateTime::currentDateTime()) <= 7) continue;
        if (d.isDir())
            QDir(d.absoluteFilePath()).removeRecursively();
        else
            QFile::remove(d.absoluteFilePath());  // a ".skipped" note
    }
    const QString dir = root.filePath(QString::fromLatin1(key));
    const QString target = QDir(dir).filePath(QFileInfo(entry).fileName());
    const QFileInfo existing(target);
    // (A folder removed above while its zip is still in use is simply unpacked again, with the same time.)
    // The note lives next to the folder, not inside it: inside it could clash with a file of the archive.
    const QString note = dir + ".skipped";
    if (existing.exists() && existing.lastModified() == zipInfo.lastModified()) {
        QFile n(note);
        if (n.open(QIODevice::ReadOnly)) *skipped = n.readAll().trimmed().toInt();
        return target;
    }
    QDir(dir).removeRecursively();
    QFile::remove(note);
    std::vector<std::string> exts;
    for (const QString& e : modelExtensions()) exts.push_back(e.toStdString());
    const QString written = QString::fromStdString(extractZipModel(zipPath.toUtf8().toStdString(),
                                                                   entry.toUtf8().toStdString(),
                                                                   dir.toUtf8().toStdString(), exts, skipped));
    if (*skipped > 0) {
        QFile n(note);
        if (n.open(QIODevice::WriteOnly)) n.write(QByteArray::number(*skipped));
    }
    QFile f(written);
    if (f.open(QIODevice::ReadWrite)) f.setFileTime(zipInfo.lastModified(), QFileDevice::FileModificationTime);
    return written;
}
}  // namespace

QString MainWindow::shownName(const QString& path) const {
    if (path == currentFile_ && !zipEntry_.isEmpty())
        return QFileInfo(path).fileName() + "  ›  " + QFileInfo(zipEntry_).fileName();
    return QFileInfo(path).fileName();
}

void MainWindow::openFile(const QString& input, int browseStep) {
    // Explorer supplies native separators. Use one absolute spelling for cache lookups and arrow keys.
    const QString path = QFileInfo(input).absoluteFilePath();
    if (loading_) {  // one file at a time: say so instead of ignoring the request
        setStatus(tx("Still loading %1 - please wait until it has finished.").arg(QFileInfo(currentFile_).fileName()));
        return;
    }
    // A zip: open a model inside it. A reload keeps the model chosen before; otherwise ask when there are several.
    QString entry;
    if (QFileInfo(path).suffix().compare("zip", Qt::CaseInsensitive) == 0) {
        if (keepViewNext_ && path == currentFile_ && !zipEntry_.isEmpty()) {
            entry = zipEntry_;
        } else if (!pendingEntry_.isEmpty()) {  // chosen earlier, while another file was loading
            entry = pendingEntry_;
            pendingEntry_.clear();
        } else {
            entry = chooseZipEntry(path);
        }
        if (entry.isEmpty()) {
            keepViewNext_ = false;
            return;
        }
        if (loading_) {  // the menu above waits for the user; meanwhile a reload started: open the choice after it
            keepViewNext_ = false;
            pendingZip_ = path;
            pendingEntry_ = entry;
            setStatus(tx("%1 opens when the current loading has finished.").arg(QFileInfo(entry).fileName()));
            return;
        }
    }
    // What the load will read: a save made while it runs is newer and must be reloaded afterwards (checkReload).
    {
        const QFileInfo fi(path);
        startSize_ = fi.size();
        startTime_ = fi.lastModified();
    }
    loading_ = true;
    pendingSteps_ = 0;
    browseStep_ = browseStep;
    loadKeepsCamera_ = browseStep != 0 && keepCameraBrowse_;
    browseFrom_.clear();  // set again only if this file fails
    if (popup_) popup_->hide();
    viewport_->clearProbe();
    previousFile_ = currentFile_;
    currentFile_ = path;
    previousZipEntry_ = zipEntry_;
    zipEntry_ = entry;
    openBtn_->setEnabled(false);
    hint_->hide();
    setStatus(tx("Loading %1 ...").arg(shownName(path)));
    layoutOverlays();
    QApplication::setOverrideCursor(Qt::BusyCursor);

    const std::string utf8 = path.toUtf8().toStdString();
    const auto quality = MeshQuality(std::clamp(QSettings().value("mesh/quality", 1).toInt(), 0, 2));
    const bool useCache = ModelCache::enabled();
    const int cacheLimit = ModelCache::limitMegabytes();
    const double cacheMinSeconds = ModelCache::minLoadSeconds();
    const bool keepView = keepViewNext_;  // a reload keeps the camera
    keepViewNext_ = false;
    loadingQuality_ = quality;
    std::shared_ptr<BrowseModel> prepared;
    if (!browseStep) {
        clearBrowseCache();
    } else {
        browseTimer_.stop();
        browseQueue_.clear();
        const auto it = browseCache_.find(path);
        if (it != browseCache_.end()) {
            if (it->second->matches(path, startSize_, startTime_, quality)) prepared = it->second;
            browseCache_.erase(it);
        }
        if (!prepared && preparing_ && preparing_->matches(path, startSize_, startTime_, quality))
            prepared = std::move(preparing_);
        if (!prepared) cancelNeighbour();  // let the user's chosen file take the reader lock first
    }
    progress_ = prepared ? prepared->progress : std::make_shared<LoadProgress>();
    const std::shared_ptr<LoadProgress> progress = progress_;
    loadClock_.restart();
    cancelBtn_->setEnabled(true);
    progressTimer_.start();
    const QString zipEntry = entry;
    QThread* t = QThread::create([this, utf8, path, zipEntry, quality, useCache, cacheLimit, cacheMinSeconds, keepView,
                                  progress, prepared, size = startSize_, modified = startTime_] {
        std::shared_ptr<Model> model;
        QString error;
        bool fromMemory = false;
        bool fresh = false;  // read from the file, so it may be worth remembering
        QString source = path;  // the model file itself (for a zip: the unpacked copy)
        int skipped = 0;        // zip side files (textures, materials) that could not be unpacked
        try {
            std::string sourceUtf8 = utf8;
            if (!zipEntry.isEmpty()) {
                progress->stage = int(LoadStage::Reading);
                source = unpackZipModel(path, zipEntry, &skipped);
                sourceUtf8 = source.toUtf8().toStdString();
            }
            if (prepared) {
                prepared->ready.acquire();
                if (progress->cancel) throw LoadCancelled();
                model = prepared->model;
                fromMemory = bool(model);
                fresh = prepared->fresh;
            }
            if (!model && useCache) model = ModelCache::load(source, int(quality));  // CADscout's own file: no waiting
            if (!model) {
                const auto lock = lockReading(*progress);  // waits while a background part file is read
                model = loadModelFile(sourceUtf8, quality, progress.get());
                fresh = true;
            }
        } catch (const LoadCancelled&) {
            error = kCancelled;
        } catch (const std::exception& e) {
            error = QString::fromUtf8(e.what());
        } catch (...) {
            error = tx("Unknown error while reading the file.");
        }
        QMetaObject::invokeMethod(
            this, [this, model, path, error, keepView, source, skipped, fromMemory] {
                onLoaded(model, path, error, keepView, source, skipped, fromMemory);
            },
            Qt::QueuedConnection);
        // Saved after the model is on its way to the window, so it does not delay it. Both only read the model.
        if (useCache && fresh && model) {
            try {
                const QFileInfo now(path);
                if (now.size() == size && now.lastModified() == modified)
                    ModelCache::store(source, int(quality), *model, cacheLimit, cacheMinSeconds);
            } catch (...) {
            }
        }
    });
    startLoader(t);
}

void MainWindow::onLoaded(std::shared_ptr<Model> model, const QString& path, const QString& error, bool keepView,
                          const QString& source, int skipped, bool fromMemory) {
    if (uninstalling_) return;  // results that arrive while the uninstall message is open
    Q_UNUSED(source);
    Q_UNUSED(skipped);
    QApplication::restoreOverrideCursor();
    loading_ = false;
    openBtn_->setEnabled(true);
    progressTimer_.stop();
    loadCard_->hide();
    if (!pendingZip_.isEmpty()) {  // a zip model chosen while this load ran: open it now
        const QString zip = pendingZip_;
        pendingZip_.clear();
        QTimer::singleShot(0, this, [this, zip] { openFile(zip); });
    }
    if (error == kCancelled) {  // Cancel pressed: nothing changes, the model shown before stays
        currentFile_ = previousFile_;
        zipEntry_ = previousZipEntry_;
        updateHint();
        layoutOverlays();
        setStatus(viewport_->hasModel() ? tx("Loading cancelled - %1").arg(info_) : tx("Loading cancelled"));
        return;
    }
    if (!model) {
        updateHint();
        layoutOverlays();
        if (keepView) {  // a reload (the file may still be being written): keep showing the old model, no pop-up
            setStatus(tx("Could not reload %1 - still showing the previous version").arg(shownName(path)));
            return;
        }
        setStatus(tx("Failed to load %1").arg(shownName(path)));
        // The model shown before stays, so the file menu, reload and the watcher keep working on that file. The arrow keys
        // continue from the failed file, so a broken file in a folder can be stepped past.
        browseFrom_ = path;
        currentFile_ = previousFile_;
        zipEntry_ = previousZipEntry_;
        QMessageBox::warning(this, "CADscout", error);
        return;
    }
    if (browseStep_ && model_ && previousZipEntry_.isEmpty() && shownQuality_ == loadingQuality_) {
        const QString previous = QFileInfo(previousFile_).absoluteFilePath();
        auto back = std::make_shared<BrowseModel>(previous, loadedSize_, loadedTime_, shownQuality_);
        back->model = model_;
        back->ready.release();
        browseCache_[previous] = back;
    }
    shownQuality_ = loadingQuality_;
    model_ = model;
    browseTimer_.start();
    browseFrom_.clear();
    titleLabel_->setText(shownName(path));
    titleLabel_->update();
    nameArrow_->show();
    setWindowTitle(shownName(path) + " - CADscout");
    // Status bar text: CAD files show loading time, faces, triangles; Bambu/Orca projects show loading time,
    // printer, nozzle size and number of filaments (Model::extraInfo).
    const QString loadTime = fromMemory ? tx("Loaded in %1 s (from memory)").arg(loadClock_.elapsed() / 1000., 0, 'f', 2) :
        (model->fromCache ? tx("Loaded in %1 s (from cache)") : tx("Loaded in %1 s")).arg(model->loadSeconds, 0, 'f', 2);
    if (!model->extraInfo.empty())
        info_ = loadTime + "  ·  " + QString::fromStdString(model->extraInfo);
    else
        info_ = loadTime + "  ·  " + tx("%1 faces").arg(model->faceCount) + "  ·  " + tx("%1 triangles").arg(model->triangleCount);
    {
        // Model size. The unit is shown only for formats that define it (or where mm is the convention).
        sizeUnit_ = extensionIsMillimetres(QFileInfo(zipEntry_.isEmpty() ? path : zipEntry_).suffix().toLower()) ? " mm" : "";
        sourceFile_ = source;
        // Textures or materials of a zip model that could not be unpacked: say so, or the missing colours look like the file's.
        if (skipped > 0)
            info_ += "  ·  " + plural(skipped, "1 texture/material file could not be unpacked",
                                      "%1 texture/material files could not be unpacked");
        infoBase_ = info_;
        updateOverallInfo();
        rememberRecent(path);
        // Watch the file, so a change on disk can reload it (Settings > General).
        loadedSize_ = startSize_;
        loadedTime_ = startTime_;
        missingChecks_ = 0;
        if (!watcher_.files().isEmpty()) watcher_.removePaths(watcher_.files());
        watcher_.addPath(path);
        // Saved again while it was loading: read the newer version too.
        const QFileInfo fi(path);
        if (fi.size() != loadedSize_ || fi.lastModified() != loadedTime_) scheduleReload();
    }
    tree_->setModel(model, shownName(path), QDir::toNativeSeparators(path));  // before the view, which reports its parts' state
    viewport_->setModel(model, keepView, loadKeepsCamera_);
    if (sectionBtn_ && sectionBtn_->isChecked()) updateSectionRange();  // the plane stays where it is (compare versions)
    if (viewport_->selectedPart() < 0) setStatus(info_);  // a reload keeps the clicked part and its status text
    infoPanel_->setSections(model->sections, keepView);
    infoTab_->setVisible(infoPanel_->hasContent());
    if (!infoPanel_->hasContent()) infoTab_->setChecked(false);
    layoutOverlays();

    if (pendingSteps_) browseFolder(std::exchange(pendingSteps_, 0));
    if (hasClick_) QTimer::singleShot(200, this, [this] { viewport_->selectAt(clickPoint_); });

    if (!screenshotPath_.isEmpty()) {
        QTimer::singleShot(500, this, [this] {
            const QPixmap px = screen()->grabWindow(winId());
            QFile log(screenshotPath_ + ".log");
            if (log.open(QIODevice::WriteOnly)) log.write(QString("%1x%2 saved=%3").arg(px.width()).arg(px.height()).arg(px.save(screenshotPath_, "BMP")).toUtf8());
            QApplication::quit();
        });
    }
}

void MainWindow::dragEnterEvent(QDragEnterEvent* e) {
    if (e->mimeData()->hasUrls()) e->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent* e) {
    const auto urls = e->mimeData()->urls();
    if (!urls.isEmpty() && urls.first().isLocalFile()) openFile(urls.first().toLocalFile());
}

// ---- Section view ----

void MainWindow::buildSectionCard(const QString& btnStyle) {
    QSettings st;
    sectionAxis_ = std::clamp(st.value("section/axis", 2).toInt(), 0, 2);
    sectionFlip_ = st.value("section/flip", false).toBool();
    sectionStep_ = std::clamp(st.value("section/step", 20.0).toDouble(), 0.1, 10000.0);

    sectionCard_ = new Panel(viewport_);
    auto* box = new QVBoxLayout(sectionCard_);
    box->setContentsMargins(14, 10, 14, 12);
    box->setSpacing(8);

    auto* top = new QHBoxLayout;
    top->setSpacing(4);
    auto* title = new QLabel(tx("Section"), sectionCard_);
    title->setStyleSheet("QLabel{background:transparent;font-size:13px;font-weight:600;}");
    top->addWidget(title);
    top->addSpacing(10);
    const QString smallStyle = btnStyle + "QToolButton{min-height:30px;padding:0 10px;}";
    const char* names[3] = {"X", "Y", "Z"};
    for (int a = 0; a < 3; ++a) {
        auto* b = new QToolButton(sectionCard_);
        b->setText(names[a]);
        b->setCheckable(true);
        b->setChecked(a == sectionAxis_);
        b->setToolTip(tx("Cut across the %1 axis").arg(names[a]));
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
        b->setStyleSheet(smallStyle);
        connect(b, &QToolButton::clicked, this, [this, a] {
            setSectionAxis(a);
            showSectionCard(false);  // axis chosen: the card closes, the arrow keys move the plane
        });
        axisBtns_[a] = b;
        top->addWidget(b);
    }
    top->addStretch(1);
    flipBtn_ = new QToolButton(sectionCard_);
    flipBtn_->setText(tx("Flip"));
    flipBtn_->setCheckable(true);
    flipBtn_->setChecked(sectionFlip_);
    flipBtn_->setToolTip(tx("Keep the other side of the plane"));
    flipBtn_->setCursor(Qt::PointingHandCursor);
    flipBtn_->setFocusPolicy(Qt::NoFocus);
    flipBtn_->setStyleSheet(smallStyle);
    connect(flipBtn_, &QToolButton::toggled, this, [this](bool on) {
        sectionFlip_ = on;
        QSettings().setValue("section/flip", on);
        setSectionPos(sectionPos_);
    });
    top->addWidget(flipBtn_);
    box->addLayout(top);

    auto* mid = new QHBoxLayout;
    mid->setSpacing(10);
    sectionSlider_ = new QSlider(Qt::Horizontal, sectionCard_);
    sectionSlider_->setFixedWidth(200);
    sectionSlider_->setCursor(Qt::PointingHandCursor);
    sectionSlider_->setFocusPolicy(Qt::NoFocus);  // the arrow keys move the plane by whole steps instead
    sectionSlider_->setStyleSheet(
        "QSlider{background:transparent;}"
        "QSlider::groove:horizontal{height:4px;border-radius:2px;background:palette(mid);}"
        "QSlider::sub-page:horizontal{height:4px;border-radius:2px;background:palette(highlight);}"
        "QSlider::handle:horizontal{width:16px;height:16px;margin:-6px 0;border-radius:8px;background:palette(highlight);}");
    connect(sectionSlider_, &QSlider::valueChanged, this, [this](int v) { setSectionPos(v / 10.0); });
    sectionPosBox_ = new ModernDoubleSpinBox(sectionCard_);
    sectionPosBox_->setDecimals(1);
    sectionPosBox_->setSingleStep(1.0);
    sectionPosBox_->setKeyboardTracking(false);
    sectionPosBox_->setMinimumWidth(110);
    sectionPosBox_->setToolTip(tx("Position of the plane"));
    connect(sectionPosBox_, &QDoubleSpinBox::valueChanged, this, [this](double v) { setSectionPos(v); });
    mid->addWidget(sectionSlider_);
    mid->addWidget(sectionPosBox_);
    box->addLayout(mid);

    auto* bottom = new QHBoxLayout;
    bottom->setSpacing(8);
    auto* stepLabel = new QLabel(tx("Step"), sectionCard_);
    stepLabel->setStyleSheet("QLabel{background:transparent;}");
    sectionStepBox_ = new ModernDoubleSpinBox(sectionCard_);
    sectionStepBox_->setDecimals(1);
    sectionStepBox_->setRange(0.1, 10000.0);
    sectionStepBox_->setValue(sectionStep_);
    sectionStepBox_->setKeyboardTracking(false);
    sectionStepBox_->setMinimumWidth(90);
    sectionStepBox_->setToolTip(tx("How far the Up / Down arrow keys move the plane"));
    connect(sectionStepBox_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        sectionStep_ = v;
        QSettings().setValue("section/step", v);
        updateSectionRange();
    });
    auto* keys = new QLabel(tx("↑ / ↓ keys move the plane by one step"), sectionCard_);
    keys->setStyleSheet("QLabel{background:transparent;color:palette(placeholder-text);}");
    bottom->addWidget(stepLabel);
    bottom->addWidget(sectionStepBox_);
    bottom->addSpacing(6);
    bottom->addWidget(keys);
    bottom->addStretch(1);
    box->addLayout(bottom);
    sectionCard_->hide();
}

void MainWindow::setSectionOn(bool on) {
    float lo = 0.f, hi = 0.f;
    if (on && !viewport_->sceneRange(sectionAxis_, lo, hi)) {
        flashStatus(tx("Open a model first, then switch on the section view."));
        QSignalBlocker block(sectionBtn_);
        sectionBtn_->setChecked(false);
        return;
    }
    sectionSettingsBtn_->setVisible(on);
    if (on) updateSectionRange();
    else viewport_->setSection(false, sectionAxis_, float(sectionPos_), sectionFlip_);
    showSectionCard(on);  // switched on: the card opens to choose the axis
}

void MainWindow::showSectionCard(bool on) {
    on = on && sectionBtn_->isChecked();
    sectionCard_->setVisible(on);
    sectionSettingsBtn_->setChecked(on);
    layoutOverlays();
}

void MainWindow::probeAtCursor() {
    const QPoint pos = viewport_->mapFromGlobal(QCursor::pos());
    if (!viewport_->rect().contains(pos)) return;
    QVector3D w;
    if (!viewport_->probe(pos, w)) {
        popup_->hide();
        flashStatus(tx("No surface under the mouse"));
        return;
    }
    // Inches only where the file's unit is known to be millimetres (as for sizes).
    const bool inch = inches_ && !sizeUnit_.isEmpty();
    const float k = inch ? 1.f / 25.4f : 1.f;
    const QString unit = inch ? QString(" in") : sizeUnit_;
    auto num = [&](float v) { return QString::number(double(v * k), 'f', inch ? 3 : 2); };
    const QString text = QString("X %1   Y %2   Z %3%4").arg(num(w.x()), num(w.y()), num(w.z()), unit);
    popup_->setText(QString("<b>X</b> %1 &nbsp; <b>Y</b> %2 &nbsp; <b>Z</b> %3%4")
                        .arg(num(w.x()), num(w.y()), num(w.z()), unit.toHtmlEscaped()));
    popup_->adjustSize();
    popup_->move(std::clamp(pos.x() + 14, 8, std::max(8, viewport_->width() - popup_->width() - 8)),
                 std::clamp(pos.y() + 14, 8, std::max(8, viewport_->height() - popup_->height() - 8)));
    popup_->show();
    popup_->raise();
    setStatus(tx("Probe: %1").arg(text));
}

void MainWindow::setSectionAxis(int axis) {
    for (int a = 0; a < 3; ++a) axisBtns_[a]->setChecked(a == axis);
    if (axis == sectionAxis_) return;
    sectionAxis_ = axis;
    QSettings().setValue("section/axis", axis);
    sectionPlaced_ = false;  // a new axis starts in the middle of the model
    updateSectionRange();
}

void MainWindow::updateSectionRange() {
    float lo = 0.f, hi = 0.f;
    if (!viewport_->sceneRange(sectionAxis_, lo, hi)) return;
    const double step = sectionStep_;
    sectionLo_ = std::floor(lo / step) * step;
    sectionHi_ = std::ceil(hi / step) * step;
    if (sectionHi_ - sectionLo_ < step) sectionHi_ = sectionLo_ + step;
    {
        QSignalBlocker b1(sectionSlider_), b2(sectionPosBox_);
        sectionSlider_->setRange(int(std::lround(sectionLo_ * 10.0)), int(std::lround(sectionHi_ * 10.0)));
        sectionSlider_->setSingleStep(10);
        sectionSlider_->setPageStep(std::max(1, int(std::lround(step * 10.0))));
        sectionPosBox_->setRange(sectionLo_, sectionHi_);
        const QString axis = QString("XYZ").mid(sectionAxis_, 1);
        sectionPosBox_->setPrefix(axis + " = ");
        sectionPosBox_->setSuffix(sizeUnit_);
        sectionStepBox_->setSuffix(sizeUnit_);
    }
    if (!sectionPlaced_) {
        sectionPlaced_ = true;
        setSectionPos(std::round((lo + hi) * 0.5));  // the middle of the model, in whole millimetres
    } else {
        setSectionPos(sectionPos_);
    }
}

void MainWindow::setSectionPos(double pos) {
    sectionPos_ = std::clamp(pos, sectionLo_, sectionHi_);
    {
        QSignalBlocker b1(sectionSlider_), b2(sectionPosBox_);
        sectionSlider_->setValue(int(std::lround(sectionPos_ * 10.0)));
        sectionPosBox_->setValue(sectionPos_);
    }
    if (sectionBtn_->isChecked()) viewport_->setSection(true, sectionAxis_, float(sectionPos_), sectionFlip_);
}

void MainWindow::stepSection(int dir) {
    if (!sectionBtn_ || !sectionBtn_->isChecked()) return;
    // From 15 with a step of 20: up goes to 20, down to 0; from a whole step it moves one step.
    const double step = sectionStep_;
    const double k = sectionPos_ / step;
    const double whole = std::round(k);
    const bool onStep = std::abs(k - whole) < 1e-6;
    double target;
    if (dir > 0) target = (onStep ? whole + 1.0 : std::ceil(k)) * step;
    else target = (onStep ? whole - 1.0 : std::floor(k)) * step;
    setSectionPos(target);
}
