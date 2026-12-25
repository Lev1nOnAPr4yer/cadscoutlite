#pragma once
#include <memory>
#include <QMatrix4x4>
#include <QOpenGLBuffer>
#include <QOpenGLFramebufferObject>
#include <QOpenGLFunctions_3_3_Core>
#include <QOpenGLShaderProgram>
#include <QOpenGLVertexArrayObject>
#include <QOpenGLWidget>
#include <QElapsedTimer>
#include <QPoint>
#include <QQuaternion>
#include <QVector2D>
#include <QVector3D>
#include <QVector4D>
#include <QVariantAnimation>
#include "Controls.h"
#include "PlateSettings.h"
#include "StepLoader.h"

class Viewport : public QOpenGLWidget, protected QOpenGLFunctions_3_3_Core {
    Q_OBJECT
public:
    explicit Viewport(QWidget* parent = nullptr);
    ~Viewport() override;

    // keepView: a reload of the same file leaves the camera where it is instead of fitting the model again (and keeps the
    // hidden, transparent and selected parts). keepCamera: another file, but the camera stays where it is (arrow keys), so
    // versions of the same part can be compared from the same angle.
    void setModel(std::shared_ptr<Model> model, bool keepView = false, bool keepCamera = false);
    // Background parts: models that are always drawn with the open one, in their own files' coordinates, so different
    // versions of a part can be seen against the parts they mount to. Clicks go to the open model first (through see-through
    // background parts); where it is not hit, backgroundClicked reports the background part. Below full opacity they are
    // see-through. Models already shown keep their graphics card copy (no new upload).
    struct BackgroundShape {
        std::shared_ptr<Model> model;
        float opacity = -1.f;  // 0.05..1 for its own opacity; below 0: the shared opacity (setBackgroundOpacity)
        bool edges = true;     // draw its edge lines
    };
    void setBackgroundModels(const std::vector<BackgroundShape>& parts);
    void setBackgroundOpacity(float opacity);  // 0.05..1, for the background parts without their own opacity
    void setBackgroundVisible(bool on);        // shared by all background parts
    bool backgroundVisible() const { return refVisible_; }
    bool hasBackground() const { return !refs_.empty(); }
    // The current view as a picture with a transparent background: no background gradient, print plates or selection
    // highlight, only the model and its edges. Drawn at `scale` times the size of the view (smooth edges) and cropped to
    // the model, with a small margin. Premultiplied ARGB; empty when nothing can be drawn.
    // Empty when it fails; *nothingVisible is set when the picture would be empty (model outside the view, all hidden).
    QImage grabTransparentImage(int scale = 3, bool* nothingVisible = nullptr);
    void setControls(const Controls& c) { controls_ = c; }
    const Controls& controls() const { return controls_; }
    void setPlateSettings(const PlateSettings& p);
    const PlateSettings& plateSettings() const { return plateSettings_; }
    bool edgesVisible() const { return showEdges_; }
    bool perspectiveEnabled() const { return perspective_; }
    bool hasModel() const { return model_ != nullptr; }
    void selectAt(const QPoint& pos, bool add = false);  // add (Ctrl): only reports the click (addClicked)
    void selectPart(int part);  // the only highlighted part; -1 clears the selection
    // Highlights several parts of the open model and background parts (from the parts tree). Does not emit partSelected.
    struct RefSelection {
        std::shared_ptr<Model> model;  // a background part
        std::vector<int> parts;        // only these parts of it; empty: all of it
    };
    void setSelection(const std::vector<int>& parts, const std::vector<RefSelection>& refs);
    // Hidden parts are not drawn, picked or copied; a new model shows everything again.
    void setPartHidden(int part, bool hidden) { setPartsHidden({part}, hidden); }
    void setPartsHidden(const std::vector<int>& parts, bool hidden);
    void showOnlyPart(int part) { showOnlyParts({part}); }
    void showOnlyParts(const std::vector<int>& parts);
    void showAllParts();
    int hiddenCount() const { return hiddenCount_; }
    // Transparent parts are see-through and cannot be clicked, so the parts behind them can be picked.
    void setPartTransparent(int part, bool on) { setPartsTransparent({part}, on); }
    void setPartsTransparent(const std::vector<int>& parts, bool on);
    const std::vector<char>& partStates() const { return hidden_; }  // per part: 0 solid, 1 hidden, 2 transparent
    void makeAllSolid();
    int transparentCount() const { return transparentCount_; }
    int selectedPart() const { return selected_; }
    bool partTransparent(int part) const { return part >= 0 && size_t(part) < hidden_.size() && hidden_[size_t(part)] == 2; }
    // Section view: everything on one side of a plane x, y or z = position (axis 0, 1, 2) is cut away; solid parts show a
    // filled face where they are cut. Without flip the side with the larger coordinates is removed.
    void setSection(bool on, int axis, float position, bool flip);
    bool sectionOn() const { return section_; }
    // Probe (the "." key): the surface point under a view position, marked with a small dot until clearProbe or the next
    // mouse press. False when there is no surface there.
    bool probe(const QPoint& pos, QVector3D& world);
    void clearProbe();
    // The range of the open model (or of the background parts when no model is open) along an axis; false when empty.
    bool sceneRange(int axis, float& lo, float& hi) const;

public slots:
    void fitToView();
    void goHome();
    void setViewDirection(const QVector3D& towardsCamera);
    // Which axis points up (X, Y or Z, or the opposite direction): orbiting turns around it and the cube's views stand on
    // it. Turns the view to look at the model standing that way.
    void setUpAxis(const QVector3D& up);
    void setEdgesVisible(bool v);
    void setPerspectiveEnabled(bool on);
    void setDarkTheme(bool dark);

signals:
    void pressed();  // any mouse button went down in the view
    void partClicked(int part, const QPoint& pos);   // a click (not a drag) on a part; pos in view coordinates
    void plateClicked(int plate, const QPoint& pos);  // a click on a file print plate (index into Model::plates)
    void orientationChanged(const QQuaternion& camToWorld);
    void upAxisChanged(const QVector3D& up);
    void partSelected(int part);  // -1 when the selection is cleared
    void partStatesChanged();     // parts were hidden, shown or made transparent (or another model is shown)
    void contextRequested(int part, const QPoint& pos);  // right click without dragging; part -1 = empty space
    // Background parts: index into the list given to setBackgroundModels (without its empty entries).
    void backgroundClicked(int index);
    void backgroundContextRequested(int index, const QPoint& pos);
    void addClicked(int part, int background);  // Ctrl + click on a part or a background part (the other one is -1)
    void graphicsFailed(const QString& message);  // the graphics driver could not build the shaders

protected:
    void initializeGL() override;
    void paintGL() override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;

private:
    struct GpuBatch {
        QOpenGLVertexArrayObject vao;
        QOpenGLBuffer vbo{QOpenGLBuffer::VertexBuffer};
        QOpenGLBuffer ibo{QOpenGLBuffer::IndexBuffer};
        int indexCount = 0;
        QVector3D color;
    };

    void renderScene();  // everything paintGL draws, into the framebuffer that is currently bound
    void uploadModel();
    void releaseGpu();
    // Puts a model's triangle batches and edge lines on the graphics card.
    void uploadMesh(const Model& m, std::vector<std::unique_ptr<GpuBatch>>& batches, QOpenGLVertexArrayObject& edgeVao,
                    QOpenGLBuffer& edgeVbo, int& edgeCount);
    void uploadRef();  // puts background parts that are not on the graphics card yet there
    bool refShown() const { return !refs_.empty() && refVisible_; }
    bool refHasSurfaces() const;  // a background part has triangles (not only lines)
    // The sphere around everything drawn: the open model (with its plates) and the background part when it is shown.
    void sceneSphere(QVector3D& centre, float& radius) const;
    // Which background parts a pass draws: the fully opaque ones, the see-through ones, or all (opaque, for picking).
    enum class RefPass { Solid, SeeThrough, All };
    void drawRefMeshes(const QMatrix4x4& mvp, const QMatrix4x4& view, RefPass pass);
    void releasePlateGpu();
    void rebuildPlates();  // decides which print plates are shown (file / custom / none) and updates the bounds
    void updateBounds();   // centre and radius of the model plus the shown plates
    void uploadPlates();
    void drawPlates(const QMatrix4x4& mvp);
    int plateAt(const QPoint& pos) const;  // file plate under the cursor, -1 if none
    // Draws the solid parts, or only the transparent ones (see-through); hidden parts never.
    void drawMeshes(const QMatrix4x4& mvp, const QMatrix4x4& view, bool transparentPass = false);
    // Which lines drawEdges draws: all, only the outlines of surfaces, or only drawing lines (parts without surfaces).
    enum class EdgeSet { All, SurfaceEdges, LinesOnly };
    void drawEdges(EdgeSet set = EdgeSet::All);  // skips hidden parts' lines and transparent parts' edges
    // Leaves out the edge lines on the back of closed solids (Model::edgeFacing) in what lineProg_ draws next; off again
    // with null. Not for a cut see-through part: its cut is not filled, so its inside shows.
    void skipBackEdges(const Model* m, bool seeThrough = false);
    // A part's box (worked out once, for sorting see-through parts); false when it has no surfaces.
    bool partBox(size_t part, QVector3D& lo, QVector3D& hi);
    std::vector<std::pair<QVector3D, QVector3D>> partBoxes_;
    std::vector<char> partBoxKnown_;  // 0 not yet, 1 known, 2 no surfaces

    // Background parts (see setBackgroundModels), each with its own graphics card buffers.
    struct RefMesh {
        std::shared_ptr<Model> model;
        float opacity = -1.f;  // own opacity, below 0 = shared
        bool edges = true;
        bool lit = false;            // highlighted (selected in the parts tree) ...
        std::vector<int> litParts;   // ... but only these parts of it; empty: all of it
        bool uploaded = false;
        std::vector<std::unique_ptr<GpuBatch>> gpu;
        QOpenGLVertexArrayObject edgeVao;
        QOpenGLBuffer edgeVbo{QOpenGLBuffer::VertexBuffer};
        int edgeCount = 0;
    };
    std::vector<std::unique_ptr<RefMesh>> refs_;
    float refAlpha(const RefMesh& r) const;  // the part's own opacity, or the shared one
    bool refPendingUpload_ = false;
    bool refVisible_ = true;
    float refOpacity_ = 0.4f;
    QVector3D refCenter_{0, 0, 0};  // sphere around all background parts
    float refRadius_ = 1.f;

    QMatrix4x4 projMatrix() const;
    QMatrix4x4 viewMatrix() const;
    QVector3D eyePosition() const;
    QVector3D cameraAxis(int i) const;  // 0 right, 1 up, 2 back (world space)
    void clipPlanes(float& nearP, float& farP) const;

    // Returns true and the world position of the surface under the widget position.
    // Transparent parts are skipped (clicks go to the parts behind them) unless includeTransparent is set (right click).
    // ref: also find the background part under the cursor where no part of the open model is hit (index into refs_, or -1).
    bool pickPoint(const QPoint& pos, QVector3D& world, int* part = nullptr, bool includeTransparent = false,
                   int* ref = nullptr);
    QVector3D unproject(const QPoint& pos, float ndcZ) const;
    void scaleAbout(const QVector3D& p, float factor);
    void rotateAbout(const QVector3D& p, const QQuaternion& r);
    bool matches(const Binding& b, QMouseEvent* e) const;
    enum class Drag { None, Orbit, Pan, Zoom, Roll };
    void beginDrag(Drag mode, const QPoint& pos);

    Controls controls_ = Controls::load();
    std::shared_ptr<Model> model_;
    bool pendingUpload_ = false;
    bool showEdges_ = true;
    bool perspective_ = false;
    bool section_ = false;
    int sectionAxis_ = 2;
    float sectionPos_ = 0.f;
    bool sectionFlip_ = false;
    QVector4D clipPlane() const;          // the kept side has dot(plane, (x, y, z, 1)) >= 0
    void setClipUniforms(bool on);        // cut (section) on or off for the mesh and line shaders
    void drawSectionCaps(const QMatrix4x4& mvp, const QMatrix4x4& view);
    // The filled cut faces, worked out from the triangles (SectionFill) when the plane, the model or the shown parts change.
    struct Cap {                   // where caps overlap, the earlier one is in front
        QVector3D color;
        int first = 0, count = 0;  // points in capVbo_
    };
    struct CapSource {             // one part to cut
        std::shared_ptr<Model> model;
        int part = -1;             // -1: the whole model
        bool operator==(const CapSource& o) const { return model == o.model && part == o.part; }
    };
    struct CapKey {                // what caps_ was worked out for
        int axis = -1;
        float position = 0.f;
        bool flip = false;
        std::vector<CapSource> sources;
        bool operator==(const CapKey& o) const {
            return axis == o.axis && position == o.position && flip == o.flip && sources == o.sources;
        }
    };
    void rebuildCaps();
    std::vector<Cap> caps_;
    CapKey capKey_;
    QOpenGLShaderProgram capProg_;
    QOpenGLVertexArrayObject capVao_;
    QOpenGLBuffer capVbo_{QOpenGLBuffer::VertexBuffer};
    bool dark_ = false;
    bool transparentExport_ = false;  // paintGL draws for grabTransparentImage
    int exportEdgeWidth_ = 1;         // grabTransparentImage: edge thickness in pixels of the bigger picture
    QSize exportSize_;                // grabTransparentImage: size of the picture being drawn
    std::vector<char> hidden_;  // per part: 0 solid, 1 hidden, 2 transparent
    std::vector<char> hiddenWasTransparent_;  // per part: hidden while transparent, so "Show all" makes it transparent again
    int hiddenCount_ = 0;
    int transparentCount_ = 0;
    QPoint rightPressPos_;
    bool rightPressed_ = false;

    QOpenGLShaderProgram meshProg_, lineProg_, bgProg_;
    std::vector<std::unique_ptr<GpuBatch>> gpu_;
    QOpenGLVertexArrayObject edgeVao_, bgVao_;
    QOpenGLBuffer edgeVbo_{QOpenGLBuffer::VertexBuffer};
    int edgeVertexCount_ = 0;
    std::unique_ptr<QOpenGLFramebufferObject> pickFbo_;
    // Copy of the depth of the solid parts while see-through parts are drawn: restored after each one, so that one
    // see-through part's front skin never hides another (renderScene).
    std::unique_ptr<QOpenGLFramebufferObject> glassDepth_;
    int glassDepthSamples_ = -1;
    // Several see-through parts: each is drawn into its own picture (colour + depth of its front skin), and these are
    // combined point by point, farthest first (glassProg_), so the order is right everywhere on the screen.
    struct GlassLayer {
        unsigned fbo = 0, color = 0, depth = 0;
    };
    std::vector<GlassLayer> glassLayers_;
    std::unique_ptr<QOpenGLFramebufferObject> glassScratch_;  // a part is drawn here, then copied into its layer
    int glassScratchSamples_ = -1;
    bool glassLayersFailed_ = false;  // the graphics driver refused: the simpler way (one order per part) is used
    QOpenGLShaderProgram glassProg_;
    bool glassProgOk_ = false;
    void releaseGlassLayers();

    // Print plates (virtual bed under the model)
    struct PlateOutline {
        std::vector<QVector2D> pts;
        float z = 0.f;
        int fileIndex = -1;  // index into Model::plates for plates that come from the file, -1 for a custom plate
    };
    PlateSettings plateSettings_ = PlateSettings::load();
    std::vector<PlateOutline> plates_;
    bool platesDirty_ = false;
    QOpenGLVertexArrayObject plateFillVao_, plateLineVao_;
    QOpenGLBuffer plateFillVbo_{QOpenGLBuffer::VertexBuffer}, plateLineVbo_{QOpenGLBuffer::VertexBuffer};
    int plateFillCount_ = 0, plateGridCount_ = 0, plateOutlineCount_ = 0;

    // Camera: orientation_ maps camera axes to world; the eye sits at target_ + orientation_ * (0,0,distance_)
    QQuaternion orientation_;
    QVector3D target_{0, 0, 0};
    float distance_ = 10.f;
    QVector3D center_{0, 0, 0};
    float radius_ = 1.f;
    static constexpr float kFov = 45.f;

    Drag drag_ = Drag::None;
    Qt::MouseButton dragButton_ = Qt::NoButton;
    QPoint last_;
    QVector3D pivot_;
    bool pivotShown_ = false;
    bool probeShown_ = false;
    QVector3D probe_;
    QVector3D upAxis_{0, 0, 1};  // the axis that points up: the turntable orbit turns around it
    float orbitSign_ = 1.f;      // turntable: -1 when the view is upside down, so the model still follows the mouse
    bool rolled_ = false;        // the view was rolled in this drag (see settleRoll)
    void changeUpAxis(const QVector3D& up);
    void settleRoll(bool smooth);  // after a roll: an axis that ended up almost vertical becomes the up axis
    void turnTo(const QQuaternion& orientation, const QVector3D& target, float distance);  // smoothly
    // View cube clicks turn the camera smoothly to the new view (orientation, and the fit of the model).
    QVariantAnimation viewAnim_;
    QQuaternion animFromQ_, animToQ_;
    QVector3D animFromT_, animToT_;
    float animFromD_ = 1.f, animToD_ = 1.f;
    void fitValues(QVector3D& target, float& distance) const;  // where fitToView puts the camera
    float panDepth_ = 1.f;
    int selected_ = -1;           // the selected part when it is the only one, else -1
    std::vector<int> highlight_;  // all highlighted parts of the open model
    bool anyHighlighted(const std::vector<int>& parts) const;
    QPoint pressPos_;
    bool leftPressed_ = false;
    bool leftAdds_ = false;
    // Zooming with the wheel keeps the point under the cursor fixed, so that point is only looked up once per burst
    // of wheel events (the look-up renders the model).
    bool wheelValid_ = false;
    QPoint wheelPos_;
    QVector3D wheelPoint_;
    QElapsedTimer wheelTimer_;
};
