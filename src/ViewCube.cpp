#include "ViewCube.h"

#include "Translate.h"

#include <QMouseEvent>
#include <QPainter>
#include <QHelpEvent>
#include <QPolygonF>
#include <QToolTip>
#include <algorithm>
#include <cmath>

namespace {
struct FaceDef {
    QVector3D n, u, v;
};

// Right-handed (u x v = n). The faces carry no text (user request 0.8.0).
const FaceDef kFaces[6] = {
    {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}},
    {{-1, 0, 0}, {0, 0, 1}, {0, 1, 0}},
    {{0, 1, 0}, {0, 0, 1}, {1, 0, 0}},
    {{0, -1, 0}, {1, 0, 0}, {0, 0, 1}},
    {{0, 0, 1}, {1, 0, 0}, {0, 1, 0}},
    {{0, 0, -1}, {0, 1, 0}, {1, 0, 0}},
};

constexpr float kZone = 0.6f;

float zoneLo(int z) { return z == 0 ? -1.f : (z == 1 ? -kZone : kZone); }
float zoneHi(int z) { return z == 0 ? -kZone : (z == 1 ? kZone : 1.f); }
}  // namespace

ViewCube::ViewCube(QWidget* parent) : QWidget(parent) {
    setMouseTracking(true);
    setFixedSize(sizeHint());
    setCursor(Qt::PointingHandCursor);
}

void ViewCube::setOrientation(const QQuaternion& q) {
    orientation_ = q;
    update();
}

QPointF ViewCube::project(const QVector3D& w) const {
    const QVector3D c = orientation_.conjugated().rotatedVector(w);
    return center_ + QPointF(c.x(), -c.y()) * scale_;
}

QPointF ViewCube::facePoint(int f, float a, float b) const {
    return project(kFaces[f].n + kFaces[f].u * a + kFaces[f].v * b);
}

bool ViewCube::faceVisible(int f) const {
    return orientation_.conjugated().rotatedVector(kFaces[f].n).z() > 0.f;
}

ViewCube::Hit ViewCube::hitTest(const QPointF& p) const {
    for (int f = 0; f < 6; ++f) {
        if (!faceVisible(f)) continue;
        const QPointF o = facePoint(f, 0, 0);
        const QPointF pu = facePoint(f, 1, 0) - o;
        const QPointF pv = facePoint(f, 0, 1) - o;
        const double det = pu.x() * pv.y() - pu.y() * pv.x();
        if (std::abs(det) < 1e-6) continue;
        const QPointF d = p - o;
        const double a = (d.x() * pv.y() - d.y() * pv.x()) / det;
        const double b = (pu.x() * d.y() - pu.y() * d.x()) / det;
        if (std::abs(a) > 1.0 || std::abs(b) > 1.0) continue;
        Hit h;
        h.face = f;
        h.zoneA = a < -kZone ? 0 : (a > kZone ? 2 : 1);
        h.zoneB = b < -kZone ? 0 : (b > kZone ? 2 : 1);
        return h;
    }
    return {};
}

// The zone as a whole-number vector: (1,0,0) a face, (1,0,1) an edge, (1,1,1) a corner. Zones on different faces with
// the same vector give the same view.
QVector3D ViewCube::zoneVector(const Hit& h) const {
    const FaceDef& d = kFaces[h.face];
    return d.n + d.u * float(h.zoneA - 1) + d.v * float(h.zoneB - 1);
}

QVector3D ViewCube::hitDirection(const Hit& h) const { return zoneVector(h).normalized(); }

void ViewCube::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);

    const QColor base = palette().color(QPalette::Window);
    const QColor text = palette().color(QPalette::WindowText);
    const QColor accent = palette().color(QPalette::Highlight);
    QColor edge = text;
    edge.setAlpha(150);

    // Draw back to front by view depth
    int order[6] = {0, 1, 2, 3, 4, 5};
    auto depth = [&](int f) { return orientation_.conjugated().rotatedVector(kFaces[f].n).z(); };
    std::sort(order, order + 6, [&](int a, int b) { return depth(a) < depth(b); });

    for (int f : order) {
        if (!faceVisible(f)) continue;
        QPolygonF poly;
        poly << facePoint(f, -1, -1) << facePoint(f, 1, -1) << facePoint(f, 1, 1) << facePoint(f, -1, 1);
        // Light, SolidWorks-like faces shaded by orientation
        const float lit = 0.80f + 0.20f * std::max(0.f, QVector3D::dotProduct(kFaces[f].n, QVector3D(0.3f, -0.5f, 0.8f).normalized()));
        QColor fill(int(238 * lit), int(240 * lit), int(244 * lit), 200);
        p.setPen(QPen(QColor(140, 146, 158), 1.2));
        p.setBrush(fill);
        p.drawPolygon(poly);
    }

    // Highlight every zone that gives the view a click would give: an edge zone lights up on both faces of the edge, a
    // corner zone on all three faces of the corner, so hovering either side of an edge shows the same thing.
    if (hover_.face >= 0) {
        const QVector3D want = zoneVector(hover_);
        QColor hl = accent;
        hl.setAlpha(140);
        p.setPen(Qt::NoPen);
        p.setBrush(hl);
        for (int f = 0; f < 6; ++f) {
            if (!faceVisible(f)) continue;
            for (int za = 0; za < 3; ++za) {
                for (int zb = 0; zb < 3; ++zb) {
                    Hit h;
                    h.face = f;
                    h.zoneA = za;
                    h.zoneB = zb;
                    if ((zoneVector(h) - want).lengthSquared() > 0.01f) continue;
                    const float a0 = zoneLo(za), a1 = zoneHi(za), b0 = zoneLo(zb), b1 = zoneHi(zb);
                    QPolygonF z;
                    z << facePoint(f, a0, b0) << facePoint(f, a1, b0) << facePoint(f, a1, b1) << facePoint(f, a0, b1);
                    p.drawPolygon(z);
                }
            }
        }
    }

    // Axis triad inside the cube
    struct Axis { QVector3D dir; QColor color; const char* name; };
    const Axis axes[3] = {{{1, 0, 0}, QColor(230, 60, 60), "X"},
                          {{0, 1, 0}, QColor(60, 180, 80), "Y"},
                          {{0, 0, 1}, QColor(60, 110, 235), "Z"}};
    QFont small = p.font();
    small.setPixelSize(11);
    small.setBold(true);
    p.setFont(small);
    const QVector3D corner(0, 0, 0);
    const QPointF origin = project(corner);
    for (const Axis& a : axes) {
        const QPointF tip = project(corner + a.dir * 0.95f);
        p.setPen(QPen(a.color, 2.4, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(origin, tip);
        p.setPen(a.color);
        const QPointF label = project(corner + a.dir * 1.3f);
        p.drawText(QRectF(label.x() - 8, label.y() - 8, 16, 16), Qt::AlignCenter, a.name);
    }

    // Which axis points up: the current one is filled, "-Y" when the model stands on its head.
    QColor quiet = text;
    quiet.setAlpha(170);
    p.setPen(quiet);
    p.drawText(QRectF(34, 121, 26, 20), Qt::AlignCenter, tx("Up"));
    for (int a = 0; a < 3; ++a) {
        const bool on = std::abs(up_[a]) > 0.5f;
        const QRectF r = upRect(a);
        if (on || upHover_ == a) {
            QColor fill = on ? axes[a].color : text;
            if (!on) fill.setAlpha(35);
            p.setPen(Qt::NoPen);
            p.setBrush(fill);
            p.drawRoundedRect(r, 5, 5);
        }
        p.setPen(on ? QColor(Qt::white) : axes[a].color);
        p.drawText(r, Qt::AlignCenter, on && up_[a] < 0.f ? QString("-") + axes[a].name : QString(axes[a].name));
    }
}

void ViewCube::setUpAxis(const QVector3D& up) {
    up_ = up;
    update();
}

int ViewCube::upHit(const QPointF& p) const {
    for (int a = 0; a < 3; ++a)
        if (upRect(a).contains(p)) return a;
    return -1;
}

bool ViewCube::event(QEvent* e) {
    if (e->type() == QEvent::ToolTip) {
        auto* h = static_cast<QHelpEvent*>(e);
        const int a = upHit(h->pos());
        const QString name = a < 0 ? QString() : QString(QChar('X' + a));
        if (a < 0) QToolTip::hideText();
        else if (std::abs(up_[a]) > 0.5f) QToolTip::showText(h->globalPos(), tx("Turn the model upside down"), this);
        else QToolTip::showText(h->globalPos(), tx("Stand the model on its %1 axis and orbit around it").arg(name), this);
        return true;
    }
    return QWidget::event(e);
}

void ViewCube::mouseMoveEvent(QMouseEvent* e) {
    if (const int a = upHit(e->position()); a != upHover_) {
        upHover_ = a;
        update();
    }
    const Hit h = upHover_ >= 0 ? Hit{} : hitTest(e->position());
    if (h.face != hover_.face || h.zoneA != hover_.zoneA || h.zoneB != hover_.zoneB) {
        hover_ = h;
        update();
    }
}

void ViewCube::leaveEvent(QEvent*) {
    hover_ = {};
    upHover_ = -1;
    update();
}

void ViewCube::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton) return;
    if (const int a = upHit(e->position()); a >= 0) {
        QVector3D up(0.f, 0.f, 0.f);
        up[a] = up_[a] > 0.5f ? -1.f : 1.f;  // the current axis again: upside down
        emit upAxisRequested(up);
        return;
    }
    const Hit h = hitTest(e->position());
    if (h.face >= 0) emit viewRequested(hitDirection(h));
}
