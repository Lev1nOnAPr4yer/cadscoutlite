#include "PartsTree.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QDir>
#include <QFileInfo>
#include <QHeaderView>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QStyledItemDelegate>
#include <QWheelEvent>
#include <algorithm>

#include "Icons.h"
#include "Translate.h"

namespace {
constexpr int kRowHeight = 28;
constexpr int kEyeWidth = 30;  // room for the eye at the right end of a row
constexpr int kIndent = 16;

class RowHeight : public QStyledItemDelegate {  // the rows are drawn by PartsTree::drawRow
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override { return {50, kRowHeight}; }
};
}  // namespace

PartsTree::PartsTree(QWidget* parent) : QTreeWidget(parent) {
    setHeaderHidden(true);
    setMinimumWidth(180);
    setFrameShape(QFrame::NoFrame);
    setIndentation(kIndent);
    setUniformRowHeights(true);
    setItemDelegate(new RowHeight(this));
    setSelectionMode(QAbstractItemView::ExtendedSelection);
    setEditTriggers(QAbstractItemView::NoEditTriggers);
    setExpandsOnDoubleClick(false);  // double click renames a group
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);  // long names are shortened
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setFocusPolicy(Qt::NoFocus);  // the arrow keys keep browsing files and moving the section plane
    viewport()->setMouseTracking(true);
    viewport()->setAutoFillBackground(false);
    viewport()->setCursor(Qt::ArrowCursor);
    setStyleSheet("QTreeWidget{background:transparent;color:palette(window-text);font-size:13px;outline:0;"
                  "border:none;padding:6px 4px 6px 6px;}");
    connect(this, &QTreeWidget::itemSelectionChanged, this, &PartsTree::selectionEdited);
    auto remember = [this](bool open) {
        return [this, open](QTreeWidgetItem* item) {
            if (building_) return;
            open_[item->data(0, KeyRole).toString()] = open;
            emit contentHeightChanged();
        };
    };
    connect(this, &QTreeWidget::itemExpanded, this, remember(true));
    connect(this, &QTreeWidget::itemCollapsed, this, remember(false));
    setBackground({}, true);
}

void PartsTree::themeChanged() {
    icons_.clear();
    viewport()->update();
}

const QIcon& PartsTree::icon(const char* name, const QColor& color) const {
    const QString key = QLatin1String(name) + color.name() + QString::number(devicePixelRatioF());
    auto it = icons_.find(key);
    if (it == icons_.end()) it = icons_.insert(key, tablerIcon(name, color, color, 16, devicePixelRatioF()));
    return it.value();
}

void PartsTree::setOpen(QTreeWidgetItem* item, bool byDefault) {
    const auto it = open_.find(item->data(0, KeyRole).toString());
    item->setExpanded(it != open_.end() ? it->second : byDefault);
}

void PartsTree::addNodes(QTreeWidgetItem* top, const Model& m, const QString& topName, const QString& subPath) {
    const bool sub = !subPath.isEmpty();
    auto nameOf = [](const Node& n) { return QString::fromStdString(n.name); };
    auto same = [&](const Node& n) {
        return nameOf(n).compare(topName, Qt::CaseInsensitive) == 0 ||
               nameOf(n).compare(QFileInfo(topName).completeBaseName(), Qt::CaseInsensitive) == 0;
    };
    int roots = 0;
    for (const Node& n : m.nodes) roots += n.parent < 0 ? 1 : 0;
    // A single part whose name says nothing new (or the only part of a background file) is not worth a row of its own: the
    // file's row stands for it. The same for the one assembly at the top that is named like the file.
    if (m.nodes.size() == 1 && m.nodes[0].part >= 0 && (sub || m.singleObject || nameOf(m.nodes[0]).isEmpty() || same(m.nodes[0]))) {
        if (!sub) {
            top->setData(0, PartIndexRole, m.nodes[0].part);
            if (size_t(m.nodes[0].part) < partItems_.size()) partItems_[size_t(m.nodes[0].part)] = top;
        }
        return;
    }
    const bool fold = roots == 1 && !m.nodes.empty() && m.nodes[0].part < 0 && same(m.nodes[0]);
    const bool openAll = !sub && m.nodes.size() <= 200;
    std::vector<QTreeWidgetItem*> items(m.nodes.size(), nullptr);
    for (size_t i = 0; i < m.nodes.size(); ++i) {
        const Node& n = m.nodes[i];
        if (i == 0 && fold) {
            items[0] = top;
            continue;
        }
        QTreeWidgetItem* parent = n.parent >= 0 && size_t(n.parent) < i ? items[size_t(n.parent)] : top;
        auto* it = new QTreeWidgetItem(parent);
        const QString name = nameOf(n).isEmpty() ? (n.part >= 0 ? tx("Part") : tx("Assembly")) : nameOf(n);
        it->setText(0, name);
        it->setToolTip(0, name);  // long names are shortened in the tree
        it->setData(0, KindRole, sub ? BackgroundSub : n.part >= 0 ? PartRow : Assembly);
        it->setData(0, PartIndexRole, n.part);
        if (sub) it->setData(0, PathRole, subPath);
        it->setData(0, KeyRole, parent->data(0, KeyRole).toString() + "/" + name);
        items[i] = it;
        if (!sub && n.part >= 0 && size_t(n.part) < partItems_.size()) partItems_[size_t(n.part)] = it;
    }
    for (size_t i = 0; i < items.size(); ++i)
        if (items[i] != top && items[i]->childCount() > 0) setOpen(items[i], openAll);
}

void PartsTree::setModel(std::shared_ptr<Model> model, const QString& fileName, const QString& filePath) {
    QSignalBlocker block(this);
    building_ = true;
    hover_ = nullptr;
    delete fileItem_;
    fileItem_ = nullptr;
    partItems_.clear();
    if (model) {
        partItems_.assign(model->parts.size(), nullptr);
        fileItem_ = new QTreeWidgetItem;
        fileItem_->setText(0, fileName);
        fileItem_->setToolTip(0, filePath);
        fileItem_->setData(0, KindRole, File);
        fileItem_->setData(0, PartIndexRole, -1);
        fileItem_->setData(0, KeyRole, QString("file"));
        insertTopLevelItem(0, fileItem_);
        addNodes(fileItem_, *model, fileName, {});
        setOpen(fileItem_, true);
    }
    building_ = false;
    block.unblock();
    emit contentHeightChanged();
    viewport()->update();
}

void PartsTree::setBackground(const std::vector<BackgroundRow>& rows, bool shown) {
    QSignalBlocker block(this);
    building_ = true;
    hover_ = nullptr;
    // Selected rows stay selected (found again by their keys).
    QStringList keys;
    for (const QTreeWidgetItem* it : selectedItems())
        if (it->data(0, KindRole).toInt() >= BackgroundRoot) keys << it->data(0, KeyRole).toString();
    const int scroll = verticalScrollBar()->value();
    delete backgroundRoot_;
    backgroundRoot_ = new QTreeWidgetItem;
    backgroundRoot_->setText(0, tx("Background Parts"));
    backgroundRoot_->setToolTip(0, tx("Always shown with the open file, to compare with it (B shows / hides them all)"));
    backgroundRoot_->setData(0, KindRole, BackgroundRoot);
    backgroundRoot_->setData(0, KeyRole, QString("background"));
    backgroundRoot_->setData(0, HiddenRole, shown ? 0 : 1);
    addTopLevelItem(backgroundRoot_);

    std::map<QString, QTreeWidgetItem*> groups;
    for (const BackgroundRow& row : rows) {
        QTreeWidgetItem* parent = backgroundRoot_;
        if (!row.group.isEmpty()) {
            QTreeWidgetItem*& g = groups[row.group];
            if (!g) {
                g = new QTreeWidgetItem(backgroundRoot_);
                g->setText(0, row.group);
                g->setToolTip(0, tx("Group: %1").arg(row.group));
                g->setData(0, KindRole, Group);
                g->setData(0, KeyRole, "group/" + row.group);
                g->setData(0, HiddenRole, 1);  // until one of its parts is shown
            }
            parent = g;
            if (row.visible) g->setData(0, HiddenRole, 0);
        }
        auto* it = new QTreeWidgetItem(parent);
        const QString name = QFileInfo(row.path).fileName();
        it->setText(0, name);
        it->setToolTip(0, QDir::toNativeSeparators(row.path));
        it->setData(0, KindRole, Background);
        it->setData(0, PathRole, row.path);
        it->setData(0, KeyRole, "part/" + row.path);
        it->setData(0, HiddenRole, row.visible ? 0 : 1);
        if (!row.model) it->setData(0, NoteRole, row.loading ? tx("loading") : tx("not loaded"));
        if (row.model) addNodes(it, *row.model, name, row.path);
        if (it->childCount() > 0) setOpen(it, false);
    }
    if (rows.empty()) {
        auto* add = new QTreeWidgetItem(backgroundRoot_);
        add->setText(0, tx("Add Parts..."));
        add->setToolTip(0, tx("Choose one or more files that are always shown with the open one"));
        add->setData(0, KindRole, AddRow);
        add->setFlags(Qt::ItemIsEnabled);
    }
    for (auto& [name, item] : groups) setOpen(item, true);
    setOpen(backgroundRoot_, true);
    if (!keys.isEmpty())
        for (QTreeWidgetItemIterator it(backgroundRoot_); *it; ++it)
            if (keys.contains((*it)->data(0, KeyRole).toString())) (*it)->setSelected(true);
    building_ = false;
    block.unblock();
    emit contentHeightChanged();
    doItemsLayout();
    verticalScrollBar()->setValue(scroll);
    viewport()->update();
}

void PartsTree::setPartStates(const std::vector<char>& states) {
    if (!fileItem_) return;
    const QSignalBlocker block(this);
    // An assembly counts as hidden when all its parts are.
    auto visit = [&](auto&& self, QTreeWidgetItem* item) -> bool {
        const int part = item->data(0, PartIndexRole).toInt();
        bool hidden = true, any = false;
        if (part >= 0) {
            any = true;
            hidden = size_t(part) < states.size() && states[size_t(part)] == 1;
        }
        for (int i = 0; i < item->childCount(); ++i) {
            any = true;
            if (!self(self, item->child(i))) hidden = false;
        }
        hidden = hidden && any;
        if (item->data(0, HiddenRole).toInt() != int(hidden)) item->setData(0, HiddenRole, int(hidden));
        return hidden;
    };
    visit(visit, fileItem_);
    viewport()->update();
}

void PartsTree::collectParts(const QTreeWidgetItem* item, std::vector<int>& parts) {
    const QVariant part = item->data(0, PartIndexRole);
    if (part.isValid() && part.toInt() >= 0) parts.push_back(part.toInt());
    for (int i = 0; i < item->childCount(); ++i) collectParts(item->child(i), parts);
}

QStringList PartsTree::pathsOf(const QTreeWidgetItem* item) {
    if (item->data(0, PathRole).isValid()) return {item->data(0, PathRole).toString()};
    QStringList paths;
    const int kind = item->data(0, KindRole).toInt();
    if (kind == BackgroundRoot || kind == Group)
        for (int i = 0; i < item->childCount(); ++i) paths += pathsOf(item->child(i));
    return paths;
}

PartsTree::Picked PartsTree::picked() const {
    Picked out;
    std::map<QString, bool> whole;  // background parts selected as a whole, not only some of their parts
    for (const QTreeWidgetItem* item : selectedItems()) {
        const int kind = item->data(0, KindRole).toInt();
        if (kind <= PartRow) {
            collectParts(item, out.parts);
        } else if (kind == BackgroundSub) {
            collectParts(item, out.background[item->data(0, PathRole).toString()]);
        } else {
            for (const QString& path : pathsOf(item)) whole[path] = true;
        }
    }
    for (const auto& [path, on] : whole) out.background[path].clear();
    auto tidy = [](std::vector<int>& v) {
        std::sort(v.begin(), v.end());
        v.erase(std::unique(v.begin(), v.end()), v.end());
    };
    tidy(out.parts);
    for (auto& [path, parts] : out.background) tidy(parts);
    return out;
}

QString PartsTree::pickedName() const {
    const auto items = selectedItems();
    return items.size() == 1 ? items[0]->text(0) : QString();
}

int PartsTree::contentHeight() const {
    auto rows = [](auto&& self, const QTreeWidgetItem* item) -> int {
        int n = 1;
        if (item->isExpanded())
            for (int i = 0; i < item->childCount(); ++i) n += self(self, item->child(i));
        return n;
    };
    int n = 0;
    for (int i = 0; i < topLevelItemCount(); ++i) n += rows(rows, topLevelItem(i));
    return n * kRowHeight + 12;  // + the space above and below (style sheet)
}

int PartsTree::clickedKind(const QPoint& pos) const {
    const QTreeWidgetItem* item = itemAt(pos);
    return item ? item->data(0, KindRole).toInt() : -1;
}

void PartsTree::selectItem(QTreeWidgetItem* item, bool add) {
    QSignalBlocker block(this);
    if (!add) clearSelection();
    if (item) {
        const bool on = !add || !item->isSelected();
        setCurrentItem(item, 0, QItemSelectionModel::NoUpdate);  // where a later Shift + click starts
        item->setSelected(on);
        for (QTreeWidgetItem* up = item->parent(); up; up = up->parent()) up->setExpanded(true);
        block.unblock();
        emit contentHeightChanged();  // first the new height, then scroll
        if (isVisible()) scrollToItem(item);
    }
    viewport()->update();
}

void PartsTree::selectPart(int part, bool add) {
    selectItem(part >= 0 && size_t(part) < partItems_.size() ? partItems_[size_t(part)] : nullptr, add);
}

QTreeWidgetItem* PartsTree::backgroundItem(const QString& path) const {
    for (int i = 0; i < backgroundRoot_->childCount(); ++i) {
        QTreeWidgetItem* item = backgroundRoot_->child(i);
        if (pathsOf(item).contains(path)) return item;
    }
    return nullptr;
}

void PartsTree::selectBackground(const QString& path, bool add) { selectItem(backgroundItem(path), add); }

bool PartsTree::onlyBackgroundSelected(const QString& path) const {
    const auto items = selectedItems();
    return items.size() == 1 && items[0] == backgroundItem(path);
}

bool PartsTree::hasEye(const QTreeWidgetItem* item) const {
    switch (item->data(0, KindRole).toInt()) {
    case File:
    case Assembly:
    case PartRow:
    case Group:
    case Background:
        return true;
    case BackgroundRoot:
        return !pathsOf(item).isEmpty();
    default:
        return false;
    }
}

QTreeWidgetItem* PartsTree::eyeAt(const QPoint& pos) const {
    QTreeWidgetItem* item = itemAt(pos);
    return item && hasEye(item) && pos.x() >= viewport()->width() - kEyeWidth ? item : nullptr;
}

void PartsTree::toggleEye(QTreeWidgetItem* item) {
    const bool show = item->data(0, HiddenRole).toInt() == 1;
    const int kind = item->data(0, KindRole).toInt();
    // The answer may rebuild the rows: nothing of `item` is used after these.
    if (kind == BackgroundRoot) {
        emit allBackgroundVisibility(show);
    } else if (kind == Group || kind == Background) {
        emit backgroundVisibility(pathsOf(item), show);
    } else {
        std::vector<int> parts;
        collectParts(item, parts);
        emit partsVisibility(parts, show);
    }
}

void PartsTree::setHover(QTreeWidgetItem* item, bool eye) {
    if (item == hover_ && eye == hoverEye_) return;
    hover_ = item;
    hoverEye_ = eye;
    viewport()->setCursor(eye || (item && item->data(0, KindRole).toInt() == AddRow) ? Qt::PointingHandCursor : Qt::ArrowCursor);
    viewport()->update();
}

void PartsTree::mousePressEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton) {
        if (QTreeWidgetItem* item = eyeAt(e->pos())) {
            eyePressed_ = true;  // the click belongs to the eye: it does not change the selection
            toggleEye(item);
            return;
        }
        const QTreeWidgetItem* item = itemAt(e->pos());
        if (item && item->data(0, KindRole).toInt() == AddRow) {
            emit addBackgroundRequested();
            return;
        }
    }
    QTreeWidget::mousePressEvent(e);
}

void PartsTree::mouseMoveEvent(QMouseEvent* e) {
    setHover(itemAt(e->pos()), eyeAt(e->pos()) != nullptr);
    if (!eyePressed_) QTreeWidget::mouseMoveEvent(e);
}

void PartsTree::mouseReleaseEvent(QMouseEvent* e) {
    if (eyePressed_) {
        eyePressed_ = false;
        return;
    }
    QTreeWidget::mouseReleaseEvent(e);
}

void PartsTree::mouseDoubleClickEvent(QMouseEvent* e) {
    QTreeWidgetItem* item = itemAt(e->pos());
    if (e->button() == Qt::LeftButton && item) {
        if (eyeAt(e->pos())) {  // two quick clicks on the eye are two clicks
            mousePressEvent(e);
            return;
        }
        if (item->data(0, KindRole).toInt() == Group && e->pos().x() >= visualItemRect(item).left()) {
            emit renameGroupRequested(item->text(0));
            return;
        }
    }
    QTreeWidget::mouseDoubleClickEvent(e);
}

void PartsTree::contextMenuEvent(QContextMenuEvent* e) {
    e->accept();
    emit menuRequested(clickedKind(viewport()->mapFromGlobal(e->globalPos())), e->globalPos());
    setHover(nullptr, false);
}

void PartsTree::leaveEvent(QEvent* e) {
    setHover(nullptr, false);
    QTreeWidget::leaveEvent(e);
}

void PartsTree::wheelEvent(QWheelEvent* e) {
    if (verticalScrollBar()->maximum() <= 0) {  // nothing to scroll: the wheel zooms the view behind
        e->ignore();
        return;
    }
    QTreeWidget::wheelEvent(e);
    e->accept();  // not at the end of the list either: the view must not suddenly zoom
}

// Text and icons lie directly on the 3D picture, so they get a soft rim in the background colour: readable on a dark part, a
// light part and the empty view alike.
static void drawTextOnView(QPainter* p, const QRect& box, const QFont& font, const QString& text, const QColor& color,
                           const QColor& rim) {
    const QFontMetricsF fm(font);
    QPainterPath path;
    path.addText(QPointF(box.left(), box.top() + (box.height() + fm.ascent() - fm.descent()) / 2.0), font, text);
    if (rim.isValid()) p->strokePath(path, QPen(rim, 3.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p->setPen(color);
    p->setFont(font);
    p->drawText(box, Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, text);
}

// The whole row is drawn here, so it looks the same with every Windows style: a rounded bar when selected or under the
// mouse, the folding arrow, the icon, the name and the eye.
void PartsTree::drawRow(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const {
    const QTreeWidgetItem* item = itemFromIndex(index);
    if (!item) return;
    const int kind = item->data(0, KindRole).toInt();
    const bool selected = item->isSelected(), hovered = item == hover_;
    const bool hidden = item->data(0, HiddenRole).toInt() == 1;
    // Greyed: hidden itself, or inside something hidden (background parts), or not there yet.
    bool dim = hidden || kind == AddRow || item->data(0, NoteRole).isValid();
    for (const QTreeWidgetItem* up = item->parent(); up && !dim; up = up->parent())
        dim = kind >= Group && up->data(0, HiddenRole).toInt() == 1;

    const QRect row(0, option.rect.top(), viewport()->width(), option.rect.height());
    const QRect cell = visualRect(index);
    const QColor text = palette().color(selected ? QPalette::HighlightedText : QPalette::WindowText);
    // Not the tree's own palette: its style sheet makes the background there transparent (black).
    const QColor background = QApplication::palette().color(QPalette::Window);
    // The rim, not needed on the bar of a selected or hovered row.
    QColor rim;
    if (!selected && !hovered) {
        rim = background;
        rim.setAlpha(200);
    }
    auto drawIcon = [&](const char* name, const QPoint& at, qreal opacity) {
        if (rim.isValid()) {
            QColor solid = rim;
            solid.setAlpha(255);
            p->setOpacity(0.35);
            for (const QPoint& d : {QPoint(-1, 0), QPoint(1, 0), QPoint(0, -1), QPoint(0, 1)})
                icon(name, solid).paint(p, QRect(at + d, QSize(16, 16)));
        }
        p->setOpacity(opacity);
        icon(name, text).paint(p, QRect(at, QSize(16, 16)));
    };
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    if (selected || hovered) {
        QColor bar = palette().color(selected ? QPalette::Highlight : QPalette::Midlight);
        bar.setAlpha(selected ? 235 : 215);
        p->setPen(Qt::NoPen);
        p->setBrush(bar);
        p->drawRoundedRect(row.adjusted(0, 1, 0, -1), 6, 6);
    }
    if (item->childCount() > 0) {
        const QPointF c(cell.left() - kIndent / 2.0, cell.center().y() + 0.5);
        QPainterPath arrow;
        if (item->isExpanded()) {
            arrow.moveTo(c + QPointF(-4, -2));
            arrow.lineTo(c + QPointF(0, 2));
            arrow.lineTo(c + QPointF(4, -2));
        } else {
            arrow.moveTo(c + QPointF(-2, -4));
            arrow.lineTo(c + QPointF(2, 0));
            arrow.lineTo(c + QPointF(-2, 4));
        }
        if (rim.isValid()) p->strokePath(arrow, QPen(rim, 4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p->setOpacity(0.8);
        p->strokePath(arrow, QPen(text, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    }
    const char* name = "cube";
    if (kind == File) name = "file-3d";
    else if (kind == Assembly || (kind == BackgroundSub && item->childCount() > 0)) name = "packages";
    else if (kind == BackgroundRoot) name = "stack-2";
    else if (kind == Group) name = "folder";
    else if (kind == AddRow) name = "plus";
    const qreal strength = !dim ? 1.0 : selected ? 0.65 : 0.5;
    drawIcon(name, QPoint(cell.left() + 3, cell.center().y() - 7), strength);

    // Greyed text is mixed with the background colour instead of see-through, so its rim stays.
    const QColor back = selected ? palette().color(QPalette::Highlight) : background;
    const QColor ink(int(text.red() * strength + back.red() * (1 - strength)),
                     int(text.green() * strength + back.green() * (1 - strength)),
                     int(text.blue() * strength + back.blue() * (1 - strength)));
    p->setOpacity(1.0);
    int right = row.right() - (hasEye(item) ? kEyeWidth : 6);
    QFont f = font();
    const QString note = item->data(0, NoteRole).toString();
    if (!note.isEmpty()) {
        const int w = QFontMetrics(f).horizontalAdvance(note);
        drawTextOnView(p, QRect(right - w, cell.top(), w + 2, cell.height()), f, note, ink, rim);
        right -= w + 8;
    }
    if (kind == File || kind == BackgroundRoot) f.setWeight(QFont::DemiBold);
    const QRect label(cell.left() + 25, cell.top(), std::max(0, right - cell.left() - 25), cell.height());
    drawTextOnView(p, label, f, QFontMetrics(f).elidedText(item->text(0), Qt::ElideRight, label.width()), ink, rim);
    if (hasEye(item))
        drawIcon(hidden ? "eye-off" : "eye", QPoint(row.right() - kEyeWidth + 7, cell.center().y() - 7),
                 hovered && hoverEye_ ? 1.0 : hidden || hovered || selected ? 0.8 : 0.5);
    p->restore();
}
