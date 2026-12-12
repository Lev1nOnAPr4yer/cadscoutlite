#pragma once
#include <QDialog>
#include <QStringList>
#include <vector>
#include "Controls.h"
#include "PlateSettings.h"
#include "BackgroundParts.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QSlider;
class QTableWidget;
class QVBoxLayout;

class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    SettingsDialog(const Controls& initial, int meshQuality, const PlateSettings& plate, QWidget* parent = nullptr);
    Controls controls() const;
    int meshQuality() const;  // 0 fast, 1 balanced, 2 high
    bool browseWithArrows() const;  // Lite only
    bool autoReload() const;  // Lite only
    bool keepCameraWhenBrowsing() const;  // the arrow keys keep the camera angle
    std::vector<BackgroundPart> backgroundParts() const;
    bool perspective() const;  // perspective instead of parallel view  // background parts with their own options, in list order
    int backgroundOpacity() const;        // percent, 5..100
    bool backgroundVisible() const;
    bool useInches() const;   // Lite only
    bool explorerMenu() const;  // "View with CADscout" in the Explorer right-click menu
    bool startMenu() const;     // Start menu shortcut (Windows search) and the "Open with" name
    bool uninstallRequested() const { return uninstallRequested_; }  // "Uninstall" confirmed (the dialog was closed)
    bool cacheEnabled() const;
    int cacheLimitMegabytes() const;
    double cacheMinSeconds() const;
    PlateSettings plateSettings() const;

private:
    struct Item {
        QWidget* widget;
        int category;
        QString keywords;  // lower-case text matched by the search box
        QTableWidget* table = nullptr;  // set for key/mouse binding tables: the search also filters their rows
    };

    int addCategory(const QString& name);
    void addItem(int category, const QString& title, const QString& description, QWidget* control);
    void addWide(int category, const QString& description, QWidget* control, const QString& keywords,
                 QTableWidget* table = nullptr);  // full-width item without a "Category: Title" line
    void buildGeneralItems(int category);  // Lite only
    void buildControlsItems(int category);
    void buildShortcutItems(int category);
    void refreshControlsTable();
    void editBinding(int index);
    void buildMeshItems(int category, int quality);
    void buildPlateItems(int category, const PlateSettings& plate);
    void buildCacheItems(int category);
    void buildBackgroundItems(int category);
    void rebuildBackgroundRows();  // per part: path, choose another file, remove; own opacity, show edges
    void refresh();
    void apply(const Controls& c);
    void accept() override;

    QLineEdit* search_;
    QListWidget* categories_;
    QLabel* heading_;
    QLabel* empty_;
    QVBoxLayout* itemsLayout_;
    std::vector<Item> items_;
    QStringList categoryNames_;

    QTableWidget* controlsTable_ = nullptr;
    static constexpr int kBindings = 4;  // orbit, pan, zoom, roll
    QComboBox* button_[kBindings];
    QComboBox* modifier_[kBindings];
    QCheckBox* invert_;
    QCheckBox* turntable_ = nullptr;
    QCheckBox* arrows_ = nullptr;  // Lite: Left/Right arrow keys open the previous/next file
    QCheckBox* reload_ = nullptr;  // Lite: reload the file when it changes on disk
    QCheckBox* keepCamera_ = nullptr;  // the arrow keys keep the camera angle
    std::vector<BackgroundPart> refParts_;
    QCheckBox* perspective_ = nullptr;  // background parts (file, own opacity, edges)
    QVBoxLayout* refRows_ = nullptr;   // their rows
    QSlider* refOpacity_ = nullptr;
    QCheckBox* refVisible_ = nullptr;
    QComboBox* units_ = nullptr;   // Lite: sizes in millimetres or inches
    QCheckBox* explorerMenu_ = nullptr;
    QCheckBox* startMenu_ = nullptr;
    bool uninstallRequested_ = false;
    QComboBox* quality_;
    QCheckBox* cacheOn_ = nullptr;
    QComboBox* cacheLimit_ = nullptr;
    QComboBox* cacheMin_ = nullptr;
    QComboBox* plateMode_;
    QDoubleSpinBox* plateWidth_;
    QDoubleSpinBox* plateDepth_;
};
