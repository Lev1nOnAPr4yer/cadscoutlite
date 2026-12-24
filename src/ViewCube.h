#pragma once
#include <QQuaternion>
#include <QVector3D>
#include <QWidget>

// Clickable orientation cube with an axis triad, and below it the choice of the axis that points up.
class ViewCube : public QWidget {
    Q_OBJECT
public:
    explicit ViewCube(QWidget* parent = nullptr);
    QSize sizeHint() const override { return {150, 146}; }

public slots:
    void setOrientation(const QQuaternion& camToWorld);
    void setUpAxis(const QVector3D& up);

signals:
    // Direction from the model towards the camera.
    void viewRequested(const QVector3D& direction);
    void upAxisRequested(const QVector3D& up);

protected:
    void paintEvent(QPaintEvent*) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void leaveEvent(QEvent*) override;
    bool event(QEvent* e) override;  // tooltips of the up axis letters

private:
    struct Hit {
        int face = -1;
        int zoneA = 1, zoneB = 1;  // 0, 1, 2 along the face axes (1 = centre)
    };
    QPointF project(const QVector3D& worldPoint) const;
    QPointF facePoint(int face, float a, float b) const;
    bool faceVisible(int face) const;
    Hit hitTest(const QPointF& p) const;
    QVector3D zoneVector(const Hit& h) const;
    QVector3D hitDirection(const Hit& h) const;

    QQuaternion orientation_;
    QRectF upRect(int axis) const { return {62.0 + 26.0 * axis, 121.0, 24.0, 20.0}; }
    int upHit(const QPointF& p) const;  // the up axis letter under the mouse, or -1

    QVector3D up_{0, 0, 1};
    int upHover_ = -1;
    QPointF center_{88, 58};
    float scale_ = 32.f;
    Hit hover_;
};
