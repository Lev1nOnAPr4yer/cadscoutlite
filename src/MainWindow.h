#pragma once
#include <QDateTime>
#include <QElapsedTimer>
#include <QFileSystemWatcher>
#include <QMainWindow>
#include <QPointer>
#include <QTimer>
#include <functional>
#include <map>
#include <memory>
#include <utility>
#include <vector>
#include "StepLoader.h"

class InfoPanel;
struct BackgroundPart;
class Viewport;
class ViewCube;
class QHBoxLayout;
class QIcon;
class QLabel;
class QMenu;
class QPushButton;
class QSlider;
class QDoubleSpinBox;
class QThread;
class QToolButton;
class PartsTree;
class QWidget;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow();
    ~MainWindow() override;
    void openFile(const QString& path, int browseStep = 0);
    void showTree();
    void setScreenshotPath(const QString& p) { screenshotPath_ = p; }
    void setClickPoint(const QPoint& p) { clickPoint_ = p; hasClick_ = true; }  // debug: select before screenshot

protected:
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dropEvent(QDropEvent* e) override;
    bool eventFilter(QObject* obj, QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;
    void changeEvent(QEvent* e) override;
    bool event(QEvent* e) override;  // re-draws the icons when the display scale changes
    void closeEvent(QCloseEvent* e) override;  // remembers the window size and position

private slots:
    void openDialog();
    void openSettings();
    void openAbout();

private:
    // Both apps draw their own top bar: no Windows title bar, so these replace its buttons and its resizing.
    void buildWindowControls(QHBoxLayout* row, const QString& btnStyle);
    void updateWindowControls();
    void layoutResizeGrips();
    void toggleMaximized();
    void updateBrand();  // "CADScout" at the left of the top bar, coloured for the light or dark theme
    QString sizeText(float x, float y, float z) const;  // "W × D × H mm" (or in) in the status bar
    QString partSizeText(size_t part) const;            // size of one part, empty when it has no triangles
    void updateOverallInfo();                            // info_ = infoBase_ + the size of the whole model (single plate only)
    void copyImage();                                    // Ctrl+C: the view as a picture with a transparent background
    void flashStatus(const QString& text);               // short message in the status bar, then the old text returns
    void reloadFile();                                   // F5: read the open file again, keeping the camera
    void scheduleReload();                               // the file changed on disk: reload once it has stopped changing
    void checkReload();
    void showInFolder();
    void showBarMenu(const QPoint& globalPos);           // right-click on the top bar
    void iconMenu(QMenu& menu);                          // look of the menus with icons
    QIcon menuIcon(const char* name) const;              // 16 px icon in the text colour
    void newWindow();                                    // Ctrl+N: choose a file and open it in a second window
    void updateLoadCard();                               // progress card while a file loads (timer)
    void cancelLoad();                                   // Cancel button / Esc while loading
    void browseFolder(int step);  // opens the next (+1) or previous (-1) model file in the current file's folder
    // Background parts (Settings > Background Part, key B): models always shown with the open one.
    // loadBackgrounds brings the shown parts in line with the list in the settings: new ones are read (each on its own
    // thread, from the cache when possible), removed ones disappear; a changed mesh quality reads all of them again.
    void loadBackgrounds();
    void startBackgroundLoad(const QString& path, int quality);
    void onBackgroundLoaded(std::shared_ptr<Model> model, const QString& path, const QString& error, int id);
    void showBackgrounds();       // hands the loaded parts to the view, in the order of the list
    void updateHint();            // "Drop a 3D model here" only when the view is empty
    void toggleBackground();      // key B: show / hide them
    void uninstall();             // Settings > General > Uninstall (confirmed there): removes everything, then quits
    void useAsBackground();       // top bar menu: adds the open file to the background parts
    void rememberRecent(const QString& path);
    void showRecentMenu();
    void openRecent(const QString& path);
    QString chooseZipEntry(const QString& zipPath);  // model inside a zip to open; empty when none or cancelled
    QString zipEntry_;          // model inside currentFile_ when it is a zip
    QString previousZipEntry_;  // the same for previousFile_
    QString sourceFile_;        // the file the shown model was read from (for a zip: the unpacked copy)
    QString pendingZip_, pendingEntry_;  // a zip model chosen while another load ran, opened when it ends
    QString shownName(const QString& path) const;  // file name for the top bar ("parts.zip › bracket.stp" for a zip)
    void layoutOverlays();
    void setStatus(const QString& text);  // text of the status bar at the bottom of the window
    void refreshIcons();
    void setBtnIcon(QToolButton* b, const QString& name);
    // Parts tree at the left: the open file's parts and the background parts, with groups.
    void setupTree();                                     // connects the tree with the view and the settings
    void updateBackgroundTree();                          // its lower half, from the list in the settings
    void applyTreeSelection(bool status);                 // highlights in the view what is selected in the tree
    void showPartStatus(int part);                        // status bar text for a selected part, -1 = the whole model
    void setTreeOpen(bool open);
    void layoutTree();                                    // place and size of the tree over the view
    void showTreeMenu(int kind, const QPoint& globalPos);
    void showModelPartsMenu(const std::vector<int>& parts, const QString& title, const QPoint& globalPos);
    void showBackgroundMenu(const QStringList& paths, const QString& title, const QPoint& globalPos);
    void addShowAllActions(QMenu& menu);                  // "Show All", "Make All Solid"
    // Changes the listed background parts in the settings, then the view and the tree.
    void editBackground(const QStringList& paths, const std::function<void(BackgroundPart&)>& change);
    void setBackgroundShown(bool on);                     // the shared switch (key B)
    void groupBackground(const QStringList& paths);
    void renameGroup(const QString& group);
    void addBackgroundFiles();
    QStringList shownRefs_;                               // paths of the background parts in the view, in its order
    // source: the file that was read (for a zip: the unpacked copy); skipped: zip side files that could not be unpacked.
    void onLoaded(std::shared_ptr<Model> model, const QString& path, const QString& error, bool keepView,
                  const QString& source, int skipped, bool fromMemory);
    QString askForModel();  // the Open dialog; empty when cancelled

    std::vector<std::pair<QToolButton*, QString>> iconButtons_;
    bool dark_ = false;
    Viewport* viewport_;
    PartsTree* tree_;
    QWidget* treeGrip_ = nullptr;  // drag to change the width of the tree
    int treeWidth_ = 260;
    std::shared_ptr<Model> model_;
    QWidget* toolbar_;
    QToolButton* openBtn_;
    QToolButton* treeBtn_ = nullptr;
    QWidget* homePanel_;
    ViewCube* cube_ = nullptr;
    QLabel* popup_ = nullptr;  // small card shown next to a clicked plate or part (Bambu/Orca files)
    InfoPanel* infoPanel_ = nullptr;  // everything the file says besides geometry (3MF projects), in sections
    QToolButton* infoTab_ = nullptr;  // small tab at the top right that opens and closes the panel
    QLabel* status_;
    QString statusText_;  // full text; the label shows a shortened copy when the window is narrow
    QLabel* hint_;
    bool loading_ = false;
    void startLoader(QThread* thread, bool speculative = false);
    void stopLoaders();
    std::vector<QPointer<QThread>> loaders_;  // include cache writers still finishing after a quick switch
    struct BrowseModel;
    std::map<QString, std::shared_ptr<BrowseModel>> browseCache_;
    std::shared_ptr<BrowseModel> preparing_;
    QStringList neighbours_, browseQueue_;
    void refreshNeighbours();
    void trimBrowseCache();
    void clearBrowseCache();
    int pendingSteps_ = 0;
    QTimer browseTimer_;
    void prepareNeighbour();
    void cancelNeighbour();
    int browseStep_ = 0;
    MeshQuality loadingQuality_ = MeshQuality::Balanced, shownQuality_ = MeshQuality::Balanced;
    std::shared_ptr<LoadProgress> progress_;  // stage, fraction and cancel flag of the running load
    QString screenshotPath_;
    bool keepViewNext_ = false;  // the next load is a reload of the open file: keep the camera
    bool loadKeepsCamera_ = false;  // the running load keeps the camera (arrow keys)
    bool keepCameraBrowse_ = true;  // Settings > General: the arrow keys keep the camera angle
    struct RefJob {
        std::shared_ptr<LoadProgress> progress;
        int id = 0;
    };
    std::map<QString, std::shared_ptr<Model>> refModels_;    // loaded background parts by path
    std::map<QString, RefJob> refJobs_;                      // background parts being read (only the newest job per path counts)
    int refLoadId_ = 0;
    int refQuality_ = -1;
    bool uninstalling_ = false;  // nothing is saved any more (window size on close)                                    // mesh quality of the loaded background parts
    QString info_;
    QString currentFile_;
    QString previousFile_;  // the file shown before a load started: back to it when the load is cancelled or fails
    QString browseFrom_;    // a file that failed to open: the arrow keys continue from it (empty otherwise)
    QLabel* brandLabel_ = nullptr;  // app name at the left of the top bar
    QWidget* nameBox_ = nullptr;    // holds the file name (and the arrow with the file menu)
    QLabel* titleLabel_ = nullptr;  // name of the open file, in the middle of the top bar
    QToolButton* minBtn_ = nullptr;
    QToolButton* maxBtn_ = nullptr;
    QToolButton* closeBtn_ = nullptr;
    std::vector<QWidget*> grips_;
    bool closeHover_ = false;
    bool dragPending_ = false;
    QToolButton* recentBtn_ = nullptr;  // small arrow next to Open: list of recent files
    bool arrowKeys_ = true;             // Left/Right open the previous/next file (Settings > General)
    QString infoBase_;                  // status text without the size of the whole model
    QString sizeUnit_;                  // " mm" for formats that define the unit, otherwise empty
    bool inches_ = false;               // Settings > General: show sizes in inches (only where the unit is mm)
    bool autoReload_ = true;            // Settings > General: reload when the file changes on disk
    // Section view (button in the bottom-right corner, card above it): cut at x, y or z = position.
    QToolButton* sectionBtn_ = nullptr;          // section view on / off
    QToolButton* sectionSettingsBtn_ = nullptr;  // opens the card again (only while the section view is on)
    QWidget* sectionCard_ = nullptr;
    QToolButton* axisBtns_[3] = {nullptr, nullptr, nullptr};
    QToolButton* flipBtn_ = nullptr;
    QSlider* sectionSlider_ = nullptr;
    QDoubleSpinBox* sectionPosBox_ = nullptr;
    QDoubleSpinBox* sectionStepBox_ = nullptr;
    int sectionAxis_ = 2;
    bool sectionFlip_ = false;
    double sectionPos_ = 0.0;
    double sectionStep_ = 20.0;
    double sectionLo_ = 0.0, sectionHi_ = 0.0;  // range of the slider (the model's range, widened to whole steps)
    bool sectionPlaced_ = false;                // the position was set for the current axis (else: middle of the model)
    void buildSectionCard(const QString& btnStyle);
    void setSectionOn(bool on);
    void setSectionAxis(int axis);
    void updateSectionRange();       // after a new model, other background parts, another axis or step
    void setSectionPos(double pos);  // clamped to the range; updates the slider, the number box and the view
    void stepSection(int dir);       // arrow keys: to the next whole step up (+1) or down (-1)
    void showSectionCard(bool on);
    void probeAtCursor();            // the "." key: coordinates of the surface point under the mouse
    void showPartMenu(int part, const QPoint& pos);  // right click in the view: hide a part, show all
    QToolButton* nameArrow_ = nullptr;  // arrow next to the file name: the same menu as a right click on the bar
    QWidget* loadCard_ = nullptr;       // "Repairing the parts... 45 %  [bar]  Cancel" while a big file loads
    QLabel* loadText_ = nullptr;
    QWidget* loadBar_ = nullptr;
    QPushButton* cancelBtn_ = nullptr;
    QTimer progressTimer_;
    QElapsedTimer loadClock_;
    static void clearStuckHover(QToolButton* b);
    QFileSystemWatcher watcher_;
    QTimer reloadTimer_;
    qint64 loadedSize_ = -1, seenSize_ = -1;  // size and time of the file as loaded / as last seen while waiting
    QDateTime loadedTime_, seenTime_;
    qint64 startSize_ = -1;  // size and time of the file when the running load started (what it reads)
    QDateTime startTime_;
    int missingChecks_ = 0;
    QPoint clickPoint_;
    bool hasClick_ = false;
};
