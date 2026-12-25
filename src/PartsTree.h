#pragma once
#include <QHash>
#include <QIcon>
#include <QStringList>
#include <QTreeWidget>
#include <map>
#include <memory>
#include <vector>
#include "StepLoader.h"

// The tree at the left, floating over the 3D view without a background of its own: the open file with its assemblies and parts, and below it the background parts
// (Settings > Background Part), which can be put into named groups. An eye at the right of a row shows / hides it. The tree
// only shows things and reports what the user does; MainWindow changes the view and the settings, then updates the tree.
class PartsTree : public QTreeWidget {
    Q_OBJECT
public:
    enum Kind { File, Assembly, PartRow, BackgroundRoot, Group, Background, BackgroundSub, AddRow };

    struct BackgroundRow {
        QString path;
        QString group;        // empty: in no group
        bool visible = true;  // its own eye
        bool loading = false;
        std::shared_ptr<Model> model;  // null while loading or when the file is missing
    };
    // What is selected, in terms of the open model and the background list.
    struct Picked {
        std::vector<int> parts;                         // parts of the open model
        std::map<QString, std::vector<int>> background;  // path -> only these parts of it (empty: all of it)
    };

    explicit PartsTree(QWidget* parent = nullptr);

    void setModel(std::shared_ptr<Model> model, const QString& fileName, const QString& filePath);
    void setBackground(const std::vector<BackgroundRow>& rows, bool shown);  // shown: the shared switch (key B)
    void setPartStates(const std::vector<char>& states);  // Viewport::partStates
    void themeChanged();

    // Selections made in the 3D view; they do not emit selectionEdited. add: Ctrl + click (adds or removes it).
    void selectPart(int part, bool add = false);
    void selectBackground(const QString& path, bool add = false);  // its whole group when it is in one
    bool onlyBackgroundSelected(const QString& path) const;        // nothing but this part (or its group) is selected

    Picked picked() const;
    int clickedKind(const QPoint& viewportPos) const;  // Kind of the row there, -1 for none
    int contentHeight() const;                         // height of all unfolded rows, so the panel is no taller than that
    QString pickedName() const;                        // text of the selected row when it is the only one

signals:
    void selectionEdited();  // by the user, in the tree
    void contentHeightChanged();  // rows were added, removed, folded or unfolded
    void partsVisibility(const std::vector<int>& parts, bool show);
    void backgroundVisibility(const QStringList& paths, bool show);
    void allBackgroundVisibility(bool show);
    void menuRequested(int kind, const QPoint& globalPos);
    void addBackgroundRequested();
    void renameGroupRequested(const QString& group);

protected:
    void drawRow(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent* e) override;
    void contextMenuEvent(QContextMenuEvent* e) override;
    void leaveEvent(QEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;

private:
    enum Role { KindRole = Qt::UserRole, PartIndexRole, PathRole, KeyRole, HiddenRole, NoteRole };
    // Rows for a model's assemblies and parts under `top`. subPath: the background part they belong to (empty: open model).
    void addNodes(QTreeWidgetItem* top, const Model& m, const QString& topName, const QString& subPath);
    void setOpen(QTreeWidgetItem* item, bool byDefault);
    static void collectParts(const QTreeWidgetItem* item, std::vector<int>& parts);
    static QStringList pathsOf(const QTreeWidgetItem* item);
    QTreeWidgetItem* backgroundItem(const QString& path) const;  // the row a click in the view selects (part or group)
    void selectItem(QTreeWidgetItem* item, bool add);
    bool hasEye(const QTreeWidgetItem* item) const;
    void toggleEye(QTreeWidgetItem* item);
    QTreeWidgetItem* eyeAt(const QPoint& pos) const;
    const QIcon& icon(const char* name, const QColor& color) const;
    void setHover(QTreeWidgetItem* item, bool eye);

    QTreeWidgetItem* fileItem_ = nullptr;
    QTreeWidgetItem* backgroundRoot_ = nullptr;
    std::vector<QTreeWidgetItem*> partItems_;
    std::map<QString, bool> open_;  // rows the user folded or unfolded, by key; kept while the program runs
    bool building_ = false;         // rows are being made: folding is not the user's
    bool eyePressed_ = false;
    QTreeWidgetItem* hover_ = nullptr;  // only compared and repainted, reset whenever rows are removed
    bool hoverEye_ = false;
    mutable QHash<QString, QIcon> icons_;
};
