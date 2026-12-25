#include "Viewport.h"

#include "SectionFill.h"
#include "Translate.h"

#include <QMouseEvent>
#include <QPainter>
#include <QTimer>
#include <QWheelEvent>
#include <algorithm>
#include <atomic>
#include <limits>
#include <cmath>
#include <map>
#include <thread>

namespace {
const char* kMeshVert = R"(#version 330 core
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNormal;
uniform mat4 uMvp;
uniform mat3 uNormalMat;
uniform vec4 uClipPlane = vec4(0.0, 0.0, 0.0, 1.0);  // section view: points with a negative distance are cut away
out vec3 vNormal;
out vec3 vWorld;
void main() {
    vNormal = uNormalMat * aNormal;
    vWorld = aPos;
    gl_ClipDistance[0] = dot(vec4(aPos, 1.0), uClipPlane);
    gl_Position = uMvp * vec4(aPos, 1.0);
}
)";

const char* kMeshFrag = R"(#version 330 core
in vec3 vNormal;
in vec3 vWorld;
uniform vec3 uColor;
uniform float uAlpha = 1.0;
layout(location=0) out vec4 fragColor;
layout(location=1) out vec4 fragPos;  // only stored by the pick pass: the exact surface point (probe, orbit pivot, zoom)
void main() {
    fragPos = vec4(vWorld, 1.0);
    vec3 n = normalize(vNormal);
    vec3 l1 = normalize(vec3(0.35, 0.45, 1.0));
    vec3 l2 = normalize(vec3(-0.6, -0.2, 0.5));
    float d = abs(dot(n, l1)) * 0.65 + abs(dot(n, l2)) * 0.25;
    float s = pow(max(abs(n.z), 0.0), 24.0) * 0.12;
    fragColor = vec4(uColor * (0.22 + d) + vec3(s), uAlpha);
}
)";

// The filled faces of a section: pieces lying side by side on the plane, each widened by uGrow (a fraction of a pixel) so
// that no gaps show between them. The faces are never cut themselves.
const char* kCapVert = R"(#version 330 core
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aWiden;
uniform mat4 uMvp;
uniform vec3 uNormal;  // in the view's directions
uniform float uGrow;
out vec3 vNormal;
out vec3 vWorld;
void main() {
    vNormal = uNormal;
    vWorld = aPos;
    gl_ClipDistance[0] = 1.0;
    float w = (uMvp * vec4(aPos, 1.0)).w;  // perspective: a pixel covers more the farther away it is
    gl_Position = uMvp * vec4(aPos + aWiden * (uGrow * w), 1.0);
}
)";

const char* kLineVert = R"(#version 330 core
layout(location=0) in vec3 aPos;
layout(location=1) in vec4 aFacing1;  // where the triangles on both sides of the line face (0 = unknown)
layout(location=2) in vec4 aFacing2;
uniform mat4 uMvp;
uniform vec4 uClipPlane = vec4(0.0, 0.0, 0.0, 1.0);
uniform bool uSkipBack = false;
uniform vec4 uEye = vec4(0.0);  // the eye's position (w 1), or without perspective the direction towards it (w 0)
void main() {
    gl_ClipDistance[0] = dot(vec4(aPos, 1.0), uClipPlane);
    if (uSkipBack) {
        vec3 toEye = normalize(uEye.xyz - aPos * uEye.w);
        if (max(dot(aFacing1.xyz, toEye), dot(aFacing2.xyz, toEye)) < -0.01) gl_ClipDistance[0] = -1.0;  // cut away
    }
    gl_Position = uMvp * vec4(aPos, 1.0);
}
)";

const char* kLineFrag = R"(#version 330 core
uniform vec3 uColor;
uniform float uAlpha = 1.0;
out vec4 fragColor;
void main() { fragColor = vec4(uColor, uAlpha); }
)";

const char* kBgVert = R"(#version 330 core
out float vT;
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    vT = 1.0 - p.y * 0.5;
    gl_ClipDistance[0] = 1.0;  // never cut by the section plane
    gl_Position = vec4(p * 2.0 - 1.0, 0.999, 1.0);
}
)";

const char* kBgFrag = R"(#version 330 core
in float vT;
uniform vec3 uTop;
uniform vec3 uBottom;
out vec4 fragColor;
void main() { fragColor = vec4(mix(uTop, uBottom, clamp(vT, 0.0, 1.0)), 1.0); }
)";

// Combines the pictures of up to 7 see-through parts point by point: sorted by depth, farthest first, each laid over
// the ones behind it. The pictures hold premultiplied colour, so the result is laid over the scene with (1, 1 - alpha).
const char* kGlassFrag = R"(#version 330 core
uniform int uCount;
uniform ivec4 uRect[7];  // the screen area of each picture (x0, y0, x1, y1); outside it the picture is empty
uniform sampler2D uC0, uC1, uC2, uC3, uC4, uC5, uC6;
uniform sampler2D uD0, uD1, uD2, uD3, uD4, uD5, uD6;
out vec4 fragColor;
bool inside(int k, ivec2 p) {
    return k < uCount && p.x >= uRect[k].x && p.y >= uRect[k].y && p.x < uRect[k].z && p.y < uRect[k].w;
}
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec4 c[7];
    float d[7];
    int n = 0;
    if (inside(0, p)) { c[n] = texelFetch(uC0, p, 0); d[n] = texelFetch(uD0, p, 0).r; if (c[n].a > 0.0) ++n; }
    if (inside(1, p)) { c[n] = texelFetch(uC1, p, 0); d[n] = texelFetch(uD1, p, 0).r; if (c[n].a > 0.0) ++n; }
    if (inside(2, p)) { c[n] = texelFetch(uC2, p, 0); d[n] = texelFetch(uD2, p, 0).r; if (c[n].a > 0.0) ++n; }
    if (inside(3, p)) { c[n] = texelFetch(uC3, p, 0); d[n] = texelFetch(uD3, p, 0).r; if (c[n].a > 0.0) ++n; }
    if (inside(4, p)) { c[n] = texelFetch(uC4, p, 0); d[n] = texelFetch(uD4, p, 0).r; if (c[n].a > 0.0) ++n; }
    if (inside(5, p)) { c[n] = texelFetch(uC5, p, 0); d[n] = texelFetch(uD5, p, 0).r; if (c[n].a > 0.0) ++n; }
    if (inside(6, p)) { c[n] = texelFetch(uC6, p, 0); d[n] = texelFetch(uD6, p, 0).r; if (c[n].a > 0.0) ++n; }
    if (n == 0) discard;
    for (int i = 1; i < n; ++i) {  // farthest (largest depth) first
        vec4 ci = c[i];
        float di = d[i];
        int j = i - 1;
        while (j >= 0 && d[j] < di) {
            c[j + 1] = c[j];
            d[j + 1] = d[j];
            --j;
        }
        c[j + 1] = ci;
        d[j + 1] = di;
    }
    vec4 acc = vec4(0.0);
    for (int i = 0; i < n; ++i) acc = c[i] + acc * (1.0 - c[i].a);
    fragColor = acc;
}
)";

constexpr Qt::KeyboardModifiers kModMask = Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier;

// The number of the axis (0/1/2 = X/Y/Z) that an axis direction lies on.
int axisIndex(const QVector3D& a) {
    return std::abs(a.x()) > 0.5f ? 0 : (std::abs(a.y()) > 0.5f ? 1 : 2);
}

QQuaternion isoOrientation(const QVector3D& upAxis = QVector3D(0, 0, 1)) {
    QVector3D side(0.f, 0.f, 0.f);
    side[(axisIndex(upAxis) + 1) % 3] = 1.f;
    const QVector3D back = (0.612f * side - 0.612f * QVector3D::crossProduct(upAxis, side) + 0.5f * upAxis).normalized();
    const QVector3D right = QVector3D::crossProduct(upAxis, back).normalized();
    const QVector3D up = QVector3D::crossProduct(back, right);
    return QQuaternion::fromAxes(right, up, back);
}
}  // namespace

Viewport::Viewport(QWidget* parent) : QOpenGLWidget(parent), orientation_(isoOrientation()) {
    setFocusPolicy(Qt::StrongFocus);
    viewAnim_.setStartValue(0.0);
    viewAnim_.setEndValue(1.0);
    viewAnim_.setDuration(350);
    viewAnim_.setEasingCurve(QEasingCurve::InOutCubic);
    connect(&viewAnim_, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
        const float t = v.toFloat();
        orientation_ = QQuaternion::slerp(animFromQ_, animToQ_, t).normalized();
        target_ = animFromT_ + (animToT_ - animFromT_) * t;
        distance_ = animFromD_ + (animToD_ - animFromD_) * t;
        wheelValid_ = false;
        emit orientationChanged(orientation_);
        update();
    });
}

Viewport::~Viewport() {
    makeCurrent();
    releaseGpu();
    refs_.clear();
    releasePlateGpu();
    pickFbo_.reset();
    glassDepth_.reset();
    releaseGlassLayers();
    if (capVao_.isCreated()) capVao_.destroy();
    if (capVbo_.isCreated()) capVbo_.destroy();
    doneCurrent();
}

void Viewport::initializeGL() {
    initializeOpenGLFunctions();
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_MULTISAMPLE);
    glEnable(GL_CLIP_DISTANCE0);  // section view; every shader writes the distance (1 = not cut while it is off)

    auto build = [](QOpenGLShaderProgram& prog, const char* vertex, const char* fragment) {
        return prog.addShaderFromSourceCode(QOpenGLShader::Vertex, vertex) &&
               prog.addShaderFromSourceCode(QOpenGLShader::Fragment, fragment) && prog.link();
    };
    if (!build(meshProg_, kMeshVert, kMeshFrag) || !build(lineProg_, kLineVert, kLineFrag) ||
        !build(bgProg_, kBgVert, kBgFrag) || !build(capProg_, kCapVert, kMeshFrag)) {
        const QString log = meshProg_.log() + lineProg_.log() + bgProg_.log() + capProg_.log();
        QTimer::singleShot(0, this, [this, log] {
            emit graphicsFailed(tx("The graphics driver could not prepare the 3D view, so models cannot be shown. Please "
                                   "update your graphics driver.") + "\n\n" + log.left(400));
        });
    }
    bgVao_.create();
    capVao_.create();
    capVao_.bind();
    capVbo_.create();
    capVbo_.bind();
    capVbo_.setUsagePattern(QOpenGLBuffer::DynamicDraw);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), reinterpret_cast<void*>(3 * sizeof(float)));
    capVao_.release();
    capVbo_.release();
    glassProgOk_ = build(glassProg_, kBgVert, kGlassFrag);  // without it, see-through parts use the simpler way

    if (pendingUpload_) uploadModel();
    if (refPendingUpload_) uploadRef();
}

bool Viewport::probe(const QPoint& pos, QVector3D& world) {
    probeShown_ = pickPoint(pos, world);
    probe_ = world;
    update();
    return probeShown_;
}

void Viewport::clearProbe() {
    if (!probeShown_) return;
    probeShown_ = false;
    update();
}

void Viewport::setSection(bool on, int axis, float position, bool flip) {
    section_ = on;
    sectionAxis_ = std::clamp(axis, 0, 2);
    sectionPos_ = position;
    sectionFlip_ = flip;
    if (!on) capKey_ = {};  // does not keep a closed model in memory; worked out again when switched on
    update();
}

bool Viewport::sceneRange(int axis, float& lo, float& hi) const {
    axis = std::clamp(axis, 0, 2);
    constexpr float kInf = std::numeric_limits<float>::infinity();
    lo = kInf;
    hi = -kInf;
    if (model_ && !model_->batches.empty()) {
        lo = model_->boundsMin[size_t(axis)];
        hi = model_->boundsMax[size_t(axis)];
    } else if (model_ && !model_->edges.empty()) {
        lo = model_->boundsMin[size_t(axis)];
        hi = model_->boundsMax[size_t(axis)];
    } else {
        for (const auto& r : refs_) {
            if (!r->model) continue;
            lo = std::min(lo, r->model->boundsMin[size_t(axis)]);
            hi = std::max(hi, r->model->boundsMax[size_t(axis)]);
        }
    }
    return lo <= hi;
}

QVector4D Viewport::clipPlane() const {
    // Kept: coordinate <= position (or >= with flip).
    QVector4D p(0.f, 0.f, 0.f, 0.f);
    const float s = sectionFlip_ ? 1.f : -1.f;
    p[sectionAxis_] = s;
    p[3] = -s * sectionPos_;
    return p;
}

void Viewport::setClipUniforms(bool on) {
    const QVector4D plane = on && section_ ? clipPlane() : QVector4D(0.f, 0.f, 0.f, 1.f);
    for (QOpenGLShaderProgram* prog : {&meshProg_, &lineProg_}) {
        prog->bind();
        prog->setUniformValue("uClipPlane", plane);
        prog->release();
    }
}

// The faces where the section plane cuts solid parts: for each colour, the stencil buffer counts the cut part's surfaces
// behind every pixel (odd = the plane lies inside the part there), then a big square on the plane is drawn in that
// colour where the count is odd. Needs closed solids (open surfaces give no or partial faces).
void Viewport::rebuildCaps() {
    // What is filled: the solid parts (not hidden, not see-through) and the opaque background parts.
    CapKey key{sectionAxis_, sectionPos_, sectionFlip_, {}};
    if (model_) {
        if (model_->parts.empty()) key.sources.push_back({model_, -1});
        for (size_t i = 0; i < model_->parts.size(); ++i)
            if (i >= hidden_.size() || hidden_[i] == 0) key.sources.push_back({model_, int(i)});
    }
    if (refShown())
        for (const auto& r : refs_) {
            if (!r->model || refAlpha(*r) < 0.995f) continue;
            if (r->model->parts.empty()) key.sources.push_back({r->model, -1});
            for (size_t i = 0; i < r->model->parts.size(); ++i) key.sources.push_back({r->model, int(i)});
        }
    if (key == capKey_) return;
    capKey_ = std::move(key);
    caps_.clear();

    const auto& sources = capKey_.sources;
    std::vector<SectionFill> fills(sources.size());
    std::vector<QVector3D> colors(sources.size());
    std::atomic<size_t> next{0};
    auto work = [&] {
        for (size_t i; (i = next++) < sources.size();) {
            const Model& m = *sources[i].model;
            std::vector<PartRange> whole;
            if (sources[i].part < 0)
                for (size_t b = 0; b < m.batches.size(); ++b)
                    whole.push_back({int(b), 0, uint32_t(m.batches[b].indices.size())});
            const std::vector<PartRange>& ranges = sources[i].part < 0 ? whole : m.parts[size_t(sources[i].part)].ranges;
            const PartRange* most = nullptr;  // a part with several colours: the face takes the most used one
            for (const PartRange& r : ranges)
                if (r.batch >= 0 && size_t(r.batch) < m.batches.size() && (!most || r.count > most->count)) most = &r;
            if (!most) continue;
            const auto& c = m.batches[size_t(most->batch)].color;
            colors[i] = QVector3D(c[0], c[1], c[2]);
            fills[i] = sectionFill(m, ranges, capKey_.axis, capKey_.position, capKey_.flip);
        }
    };
    size_t triangles = 0;
    const Model* counted = nullptr;
    for (const CapSource& s : sources)
        if (s.model.get() != counted) triangles += (counted = s.model.get())->triangleCount;
    std::vector<std::thread> threads;
    if (triangles > 200000)
        for (size_t t = 1; t < std::min({sources.size(), size_t(std::thread::hardware_concurrency()), size_t(8)}); ++t)
            threads.emplace_back(work);
    work();
    for (std::thread& t : threads) t.join();

    std::vector<float> data;
    for (size_t i = 0; i < fills.size(); ++i) {
        const std::vector<float>& f = fills[i].vertices;
        if (f.empty()) continue;
        caps_.push_back({colors[i], int(data.size() / 6), int(f.size() / 6)});
        data.insert(data.end(), f.begin(), f.end());
    }
    capVbo_.bind();
    capVbo_.allocate(data.data(), int(data.size() * sizeof(float)));
    capVbo_.release();
}

void Viewport::drawSectionCaps(const QMatrix4x4& mvp, const QMatrix4x4& view) {
    rebuildCaps();
    if (caps_.empty()) return;
    QVector3D n(0.f, 0.f, 0.f), v(0.f, 0.f, 0.f);
    n[sectionAxis_] = 1.f;
    v[(sectionAxis_ + 2) % 3] = 1.f;  // the direction in which the pieces are widened
    GLint vp[4] = {0, 0, 1, 1};
    glGetIntegerv(GL_VIEWPORT, vp);
    const float pixel = 2.f / (projMatrix()(1, 1) * float(std::max(vp[3], 1)));
    const QVector3D onScreen = view.mapVector(v);
    const float slant = std::max(0.05f, std::hypot(onScreen.x(), onScreen.y()));
    capProg_.bind();
    capProg_.setUniformValue("uMvp", mvp);
    capProg_.setUniformValue("uNormal", view.mapVector(n));
    capProg_.setUniformValue("uGrow", 0.05f * pixel / slant);
    capProg_.setUniformValue("uAlpha", 1.f);
    capVao_.bind();
    // All faces lie on the same plane, so their depths cannot tell which is in front where they overlap (a model part inside
    // a solid background part). So: colours without storing depths, last face first, and the depths of all afterwards.
    glDepthMask(GL_FALSE);
    for (auto c = caps_.rbegin(); c != caps_.rend(); ++c) {
        capProg_.setUniformValue("uColor", c->color * 0.82f);
        glDrawArrays(GL_TRIANGLES, c->first, c->count);
    }
    glDepthMask(GL_TRUE);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glDrawArrays(GL_TRIANGLES, 0, caps_.back().first + caps_.back().count);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    capVao_.release();
    capProg_.release();
}

void Viewport::releaseGlassLayers() {
    for (GlassLayer& l : glassLayers_) {
        if (l.fbo) glDeleteFramebuffers(1, &l.fbo);
        if (l.color) glDeleteTextures(1, &l.color);
        if (l.depth) glDeleteTextures(1, &l.depth);
    }
    glassLayers_.clear();
    glassScratch_.reset();
    glassScratchSamples_ = -1;
}

void Viewport::releaseGpu() {
    gpu_.clear();
    if (edgeVao_.isCreated()) edgeVao_.destroy();
    if (edgeVbo_.isCreated()) edgeVbo_.destroy();
    edgeVertexCount_ = 0;
}

void Viewport::setBackgroundModels(const std::vector<BackgroundShape>& parts) {
    // Keep the parts that are already shown (and their graphics card buffers), add the new ones.
    std::vector<std::unique_ptr<RefMesh>> next;
    for (const BackgroundShape& part : parts) {
        const auto& m = part.model;
        if (!m) continue;
        auto it = std::find_if(refs_.begin(), refs_.end(), [&](const auto& r) { return r && r->model == m; });
        if (it != refs_.end()) {
            next.push_back(std::move(*it));
        } else {
            next.push_back(std::make_unique<RefMesh>());
            next.back()->model = m;
        }
        next.back()->opacity = part.opacity < 0.f ? -1.f : std::clamp(part.opacity, 0.05f, 1.f);
        next.back()->edges = part.edges;
    }
    const bool current = isValid();
    if (current) makeCurrent();  // the dropped parts free their buffers with the context current
    refs_ = std::move(next);
    // The sphere around all of them (from their boxes).
    QVector3D mn(1e30f, 1e30f, 1e30f), mx(-1e30f, -1e30f, -1e30f);
    for (const auto& r : refs_) {
        for (int k = 0; k < 3; ++k) {
            mn[k] = std::min(mn[k], r->model->boundsMin[k]);
            mx[k] = std::max(mx[k], r->model->boundsMax[k]);
        }
    }
    if (!refs_.empty()) {
        refCenter_ = (mn + mx) * 0.5f;
        refRadius_ = std::max((mx - mn).length() * 0.5f, 1e-6f);
    }
    refPendingUpload_ = true;
    wheelValid_ = false;
    if (current) {
        uploadRef();
        doneCurrent();
    }
    update();
}

bool Viewport::refHasSurfaces() const {
    for (const auto& r : refs_)
        if (!r->gpu.empty()) return true;
    return false;
}

void Viewport::setBackgroundOpacity(float opacity) {
    refOpacity_ = std::clamp(opacity, 0.05f, 1.f);
    update();
}

void Viewport::setBackgroundVisible(bool on) {
    refVisible_ = on;
    wheelValid_ = false;
    update();
}

void Viewport::sceneSphere(QVector3D& centre, float& radius) const {
    if (!refShown()) {
        centre = center_;
        radius = radius_;
        return;
    }
    if (!model_) {
        centre = refCenter_;
        radius = refRadius_;
        return;
    }
    // The smallest sphere around both spheres.
    const QVector3D d = refCenter_ - center_;
    const float dist = d.length();
    if (dist + refRadius_ <= radius_) {
        centre = center_;
        radius = radius_;
    } else if (dist + radius_ <= refRadius_) {
        centre = refCenter_;
        radius = refRadius_;
    } else {
        radius = (dist + radius_ + refRadius_) * 0.5f;
        centre = center_ + d * ((radius - radius_) / std::max(dist, 1e-9f));
    }
}

void Viewport::setEdgesVisible(bool v) {
    showEdges_ = v;
    update();
}

void Viewport::setDarkTheme(bool dark) {
    dark_ = dark;
    update();
}

bool Viewport::anyHighlighted(const std::vector<int>& parts) const {
    if (highlight_.empty()) return false;
    std::vector<char> in(hidden_.size(), char(0));
    for (int p : parts)
        if (p >= 0 && size_t(p) < in.size()) in[size_t(p)] = 1;
    return std::any_of(highlight_.begin(), highlight_.end(), [&](int p) { return size_t(p) < in.size() && in[size_t(p)]; });
}

void Viewport::setPartsHidden(const std::vector<int>& parts, bool hide) {
    if (!model_) return;
    bool changed = false;
    for (int part : parts) {
        if (part < 0 || size_t(part) >= hidden_.size() || (hidden_[size_t(part)] == 1) == hide) continue;
        char& s = hidden_[size_t(part)];
        char& was = hiddenWasTransparent_[size_t(part)];  // shown again later, it is transparent again
        if (hide) {
            if (s == 2) --transparentCount_;
            was = s == 2;
            s = 1;
        } else {
            s = was ? 2 : 0;
            if (was) ++transparentCount_;
            was = 0;
        }
        hiddenCount_ += hide ? 1 : -1;
        changed = true;
    }
    if (!changed) return;
    if (hide && anyHighlighted(parts)) selectPart(-1);
    wheelValid_ = false;
    emit partStatesChanged();
    update();
}

void Viewport::showOnlyParts(const std::vector<int>& parts) {
    if (!model_) return;
    std::vector<char> keep(hidden_.size(), char(0));
    for (int p : parts)
        if (p >= 0 && size_t(p) < keep.size()) keep[size_t(p)] = 1;
    if (std::find(keep.begin(), keep.end(), char(1)) == keep.end()) return;
    hiddenCount_ = 0;
    transparentCount_ = 0;
    for (size_t i = 0; i < hidden_.size(); ++i) {
        const bool glass = hidden_[i] == 2 || (hidden_[i] == 1 && hiddenWasTransparent_[i]);
        // The parts shown keep their own look (a transparent part stays transparent).
        hidden_[i] = keep[i] ? (glass ? 2 : 0) : 1;
        hiddenWasTransparent_[i] = !keep[i] && glass;
        if (!keep[i]) ++hiddenCount_;
        else if (glass) ++transparentCount_;
    }
    if (std::any_of(highlight_.begin(), highlight_.end(), [&](int p) { return size_t(p) >= keep.size() || !keep[size_t(p)]; }))
        selectPart(-1);
    wheelValid_ = false;
    emit partStatesChanged();
    update();
}

void Viewport::showAllParts() {
    for (size_t i = 0; i < hidden_.size(); ++i) {
        if (hidden_[i] != 1) continue;
        hidden_[i] = hiddenWasTransparent_[i] ? 2 : 0;
        if (hidden_[i] == 2) ++transparentCount_;
        hiddenWasTransparent_[i] = 0;
    }
    hiddenCount_ = 0;
    emit partStatesChanged();
    update();
}

void Viewport::setPartsTransparent(const std::vector<int>& parts, bool on) {
    if (!model_) return;
    bool changed = false;
    for (int part : parts) {
        if (part < 0 || size_t(part) >= hidden_.size()) continue;
        char& s = hidden_[size_t(part)];
        if (s == 1 || (s == 2) == on) continue;
        s = on ? 2 : 0;
        transparentCount_ += on ? 1 : -1;
        changed = true;
    }
    if (!changed) return;
    if (on && anyHighlighted(parts)) selectPart(-1);
    emit partStatesChanged();
    update();
}

void Viewport::makeAllSolid() {
    for (char& s : hidden_)
        if (s == 2) s = 0;
    std::fill(hiddenWasTransparent_.begin(), hiddenWasTransparent_.end(), char(0));
    transparentCount_ = 0;
    emit partStatesChanged();
    update();
}

void Viewport::setModel(std::shared_ptr<Model> model, bool keepView, bool keepCamera) {
    // Another file opened with the arrow keys keeps the camera too, once a model was shown (the first one is fitted).
    const bool keepCam = keepView || (keepCamera && model_ != nullptr);
    // A reload of the same file keeps the hidden and transparent parts, found again by their names (the parts may come in
    // another order, and parts can be added or removed). Any other model shows everything.
    std::map<std::string, std::vector<std::pair<char, char>>> byName;  // name -> states, in the old order
    if (keepView && model_ && model)
        for (size_t i = 0; i < model_->parts.size() && i < hidden_.size(); ++i)
            if (hidden_[i] != 0 || hiddenWasTransparent_[i]) byName[model_->parts[i].name].push_back({hidden_[i], hiddenWasTransparent_[i]});
    // The clicked part stays selected too: found as the same name's n-th part.
    std::string selName;
    int selNth = -1;
    if (keepView && model_ && model && selected_ >= 0 && size_t(selected_) < model_->parts.size()) {
        selName = model_->parts[size_t(selected_)].name;
        selNth = 0;
        for (int i = 0; i < selected_; ++i) selNth += model_->parts[size_t(i)].name == selName ? 1 : 0;
    }
    model_ = std::move(model);
    const size_t count = model_ ? model_->parts.size() : 0;
    hidden_.assign(count, char(0));
    hiddenWasTransparent_.assign(count, char(0));
    partBoxes_.assign(count, {});
    partBoxKnown_.assign(count, char(0));
    hiddenCount_ = 0;
    transparentCount_ = 0;
    std::map<std::string, size_t> used;  // parts with the same name take the old states in turn
    for (size_t i = 0; i < count && !byName.empty(); ++i) {
        const auto it = byName.find(model_->parts[i].name);
        if (it == byName.end()) continue;
        size_t& k = used[it->first];
        if (k >= it->second.size()) continue;
        hidden_[i] = it->second[k].first;
        hiddenWasTransparent_[i] = it->second[k].second;
        ++k;
        hiddenCount_ += hidden_[i] == 1 ? 1 : 0;
        transparentCount_ += hidden_[i] == 2 ? 1 : 0;
    }
    wheelValid_ = false;
    selected_ = -1;
    for (size_t i = 0; selNth >= 0 && i < count; ++i)
        if (model_->parts[i].name == selName && selNth-- == 0 && hidden_[i] != 1) selected_ = int(i);
    highlight_.clear();
    if (selected_ >= 0) highlight_.push_back(selected_);
    for (auto& r : refs_) {
        r->lit = false;
        r->litParts.clear();
    }
    emit partStatesChanged();
    emit partSelected(selected_);
    pendingUpload_ = true;
    rebuildPlates();  // also sets the centre and radius used by "Fit"
    if (!keepCam) {  // a newly opened model stands on Z again
        changeUpAxis(QVector3D(0, 0, 1));
        orientation_ = isoOrientation();
    }
    if (isValid()) {
        makeCurrent();
        uploadModel();
        doneCurrent();
    }
    if (keepCam) update();
    else fitToView();
}

QImage Viewport::grabTransparentImage(int scale, bool* nothingVisible) {
    if (nothingVisible) *nothingVisible = false;
    if (!isValid() || !model_) return {};
    makeCurrent();
    // Bigger than the view, but within what the graphics card can make.
    GLint maxSize = 4096;
    glGetIntegerv(GL_MAX_RENDERBUFFER_SIZE, &maxSize);
    const qreal dpr = devicePixelRatioF();
    const QSize base(int(width() * dpr), int(height() * dpr));
    scale = std::max(1, scale);
    while (scale > 1 && std::max(base.width(), base.height()) * scale > std::min(maxSize, 8192)) --scale;
    const QSize size = base * scale;

    QOpenGLFramebufferObjectFormat format;
    format.setAttachment(QOpenGLFramebufferObject::CombinedDepthStencil);
    format.setSamples(4);  // smooth edges
    QImage image;
    {
        QOpenGLFramebufferObject fbo(size, format);
        if (fbo.isValid()) {
            transparentExport_ = true;
            fbo.bind();
            glViewport(0, 0, size.width(), size.height());
            exportEdgeWidth_ = scale;  // edges keep their look at the bigger size (see renderScene)
            exportSize_ = size;
            renderScene();
            exportEdgeWidth_ = 1;
            fbo.release();
            transparentExport_ = false;
            image = fbo.toImage(true).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        }
    }
    doneCurrent();
    update();
    if (image.isNull()) return {};

    // Crop to the model (every pixel that is not fully transparent) plus a small margin.
    int left = image.width(), top = image.height(), right = -1, bottom = -1;
    for (int y = 0; y < image.height(); ++y) {
        const QRgb* row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            if (qAlpha(row[x]) == 0) continue;
            left = std::min(left, x);
            right = std::max(right, x);
            top = std::min(top, y);
            bottom = std::max(bottom, y);
        }
    }
    if (right < left || bottom < top) {  // nothing visible (model moved out of the view, or all parts hidden)
        if (nothingVisible) *nothingVisible = true;
        return {};
    }
    const int margin = std::max(8, std::max(right - left, bottom - top) / 50);
    const QRect crop = QRect(QPoint(left - margin, top - margin), QPoint(right + margin, bottom + margin)) & image.rect();
    return image.copy(crop);
}

void Viewport::setPlateSettings(const PlateSettings& p) {
    plateSettings_ = p;
    rebuildPlates();
    update();
}

void Viewport::updateBounds() {
    if (!model_) return;
    const auto& a = model_->boundsMin;
    const auto& b = model_->boundsMax;
    QVector3D mn(a[0], a[1], a[2]), mx(b[0], b[1], b[2]);
    for (const PlateOutline& pl : plates_) {
        for (const QVector2D& p : pl.pts) {
            mn = QVector3D(std::min(mn.x(), p.x()), std::min(mn.y(), p.y()), std::min(mn.z(), pl.z));
            mx = QVector3D(std::max(mx.x(), p.x()), std::max(mx.y(), p.y()), std::max(mx.z(), pl.z));
        }
    }
    center_ = (mn + mx) * 0.5f;
    radius_ = std::max((mx - mn).length() * 0.5f, 1e-6f);
}

void Viewport::rebuildPlates() {
    plates_.clear();
    if (model_) {
        if (plateSettings_.mode == PlateSettings::Mode::Custom) {
            // One plate of the chosen size, centred under the model's footprint, at its lowest point.
            const float cx = (model_->boundsMin[0] + model_->boundsMax[0]) * 0.5f;
            const float cy = (model_->boundsMin[1] + model_->boundsMax[1]) * 0.5f;
            const float hw = plateSettings_.width * 0.5f, hd = plateSettings_.depth * 0.5f;
            PlateOutline p;
            p.z = model_->boundsMin[2];
            p.pts = {QVector2D(cx - hw, cy - hd), QVector2D(cx + hw, cy - hd), QVector2D(cx + hw, cy + hd),
                     QVector2D(cx - hw, cy + hd)};
            plates_.push_back(std::move(p));
        } else if (plateSettings_.mode == PlateSettings::Mode::Auto) {
            int fileIndex = 0;
            for (const PlateShape& shape : model_->plates) {  // the printer bed(s) stored in the file
                PlateOutline p;
                p.fileIndex = fileIndex++;
                for (const auto& v : shape.outline) p.pts.emplace_back(v[0], v[1]);
                plates_.push_back(std::move(p));
            }
        }
    }
    platesDirty_ = true;
    updateBounds();
}

void Viewport::releasePlateGpu() {
    if (plateFillVao_.isCreated()) plateFillVao_.destroy();
    if (plateFillVbo_.isCreated()) plateFillVbo_.destroy();
    if (plateLineVao_.isCreated()) plateLineVao_.destroy();
    if (plateLineVbo_.isCreated()) plateLineVbo_.destroy();
    plateFillCount_ = plateGridCount_ = plateOutlineCount_ = 0;
}

// Fill (triangle fan, the beds are convex), a 10 mm grid clipped to the bed, and the outline.
void Viewport::uploadPlates() {
    platesDirty_ = false;
    releasePlateGpu();
    std::vector<float> fill, grid, outline;
    auto push = [](std::vector<float>& v, float x, float y, float z) {
        v.push_back(x);
        v.push_back(y);
        v.push_back(z);
    };
    for (const PlateOutline& pl : plates_) {
        const auto& p = pl.pts;
        if (p.size() < 3) continue;
        QVector2D centre(0.f, 0.f);
        float minX = p[0].x(), maxX = minX, minY = p[0].y(), maxY = minY;
        for (const QVector2D& v : p) {
            centre += v;
            minX = std::min(minX, v.x());
            maxX = std::max(maxX, v.x());
            minY = std::min(minY, v.y());
            maxY = std::max(maxY, v.y());
        }
        centre /= float(p.size());
        for (size_t i = 0; i < p.size(); ++i) {
            const QVector2D& a = p[i];
            const QVector2D& b = p[(i + 1) % p.size()];
            push(fill, centre.x(), centre.y(), pl.z);
            push(fill, a.x(), a.y(), pl.z);
            push(fill, b.x(), b.y(), pl.z);
            push(outline, a.x(), a.y(), pl.z);
            push(outline, b.x(), b.y(), pl.z);
        }
        float step = 10.f;
        while (std::max(maxX - minX, maxY - minY) / step > 60.f) step *= 2.f;  // keep huge plates light
        for (float x = minX + step; x < maxX - 0.01f; x += step) {
            float lo = 1e30f, hi = -1e30f;
            for (size_t i = 0; i < p.size(); ++i) {
                const QVector2D& a = p[i];
                const QVector2D& b = p[(i + 1) % p.size()];
                if ((a.x() - x) * (b.x() - x) > 0.f || a.x() == b.x()) continue;
                const float y = a.y() + (x - a.x()) / (b.x() - a.x()) * (b.y() - a.y());
                lo = std::min(lo, y);
                hi = std::max(hi, y);
            }
            if (hi > lo) { push(grid, x, lo, pl.z); push(grid, x, hi, pl.z); }
        }
        for (float y = minY + step; y < maxY - 0.01f; y += step) {
            float lo = 1e30f, hi = -1e30f;
            for (size_t i = 0; i < p.size(); ++i) {
                const QVector2D& a = p[i];
                const QVector2D& b = p[(i + 1) % p.size()];
                if ((a.y() - y) * (b.y() - y) > 0.f || a.y() == b.y()) continue;
                const float x = a.x() + (y - a.y()) / (b.y() - a.y()) * (b.x() - a.x());
                lo = std::min(lo, x);
                hi = std::max(hi, x);
            }
            if (hi > lo) { push(grid, lo, y, pl.z); push(grid, hi, y, pl.z); }
        }
    }
    plateFillCount_ = int(fill.size() / 3);
    plateGridCount_ = int(grid.size() / 3);
    plateOutlineCount_ = int(outline.size() / 3);
    if (plateFillCount_ == 0) return;

    plateFillVao_.create();
    plateFillVao_.bind();
    plateFillVbo_.create();
    plateFillVbo_.bind();
    plateFillVbo_.allocate(fill.data(), int(fill.size() * sizeof(float)));
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), nullptr);
    plateFillVao_.release();

    std::vector<float> lines = grid;  // grid first, then the outline
    lines.insert(lines.end(), outline.begin(), outline.end());
    plateLineVao_.create();
    plateLineVao_.bind();
    plateLineVbo_.create();
    plateLineVbo_.bind();
    plateLineVbo_.allocate(lines.data(), int(lines.size() * sizeof(float)));
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), nullptr);
    plateLineVao_.release();
}

// Translucent bed: it never writes depth, so it cannot hide the model, and it is not part of picking.
void Viewport::drawPlates(const QMatrix4x4& mvp) {
    if (plateFillCount_ == 0) return;
    const QVector3D fillColor = dark_ ? QVector3D(0.55f, 0.62f, 0.75f) : QVector3D(0.30f, 0.38f, 0.50f);
    const QVector3D gridColor = dark_ ? QVector3D(0.75f, 0.80f, 0.90f) : QVector3D(0.20f, 0.25f, 0.35f);
    const QVector3D outlineColor = dark_ ? QVector3D(0.80f, 0.85f, 0.95f) : QVector3D(0.25f, 0.32f, 0.45f);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    glDepthFunc(GL_LEQUAL);
    lineProg_.bind();
    lineProg_.setUniformValue("uMvp", mvp);

    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(2.f, 2.f);
    lineProg_.setUniformValue("uColor", fillColor);
    lineProg_.setUniformValue("uAlpha", dark_ ? 0.22f : 0.18f);
    plateFillVao_.bind();
    glDrawArrays(GL_TRIANGLES, 0, plateFillCount_);
    plateFillVao_.release();
    glDisable(GL_POLYGON_OFFSET_FILL);

    plateLineVao_.bind();
    lineProg_.setUniformValue("uColor", gridColor);
    lineProg_.setUniformValue("uAlpha", dark_ ? 0.18f : 0.15f);
    if (plateGridCount_ > 0) glDrawArrays(GL_LINES, 0, plateGridCount_);
    lineProg_.setUniformValue("uColor", outlineColor);
    lineProg_.setUniformValue("uAlpha", 0.85f);
    glDrawArrays(GL_LINES, plateGridCount_, plateOutlineCount_);
    plateLineVao_.release();

    lineProg_.setUniformValue("uAlpha", 1.0f);  // the edge and picking passes expect an opaque line shader
    lineProg_.release();
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LESS);
    glDisable(GL_BLEND);
}

void Viewport::uploadModel() {
    pendingUpload_ = false;
    releaseGpu();
    if (model_) uploadMesh(*model_, gpu_, edgeVao_, edgeVbo_, edgeVertexCount_);
}

void Viewport::uploadRef() {
    refPendingUpload_ = false;
    for (auto& r : refs_) {
        if (r->uploaded) continue;
        uploadMesh(*r->model, r->gpu, r->edgeVao, r->edgeVbo, r->edgeCount);
        r->uploaded = true;
    }
}

void Viewport::uploadMesh(const Model& m, std::vector<std::unique_ptr<GpuBatch>>& batches, QOpenGLVertexArrayObject& edgeVao,
                          QOpenGLBuffer& edgeVbo, int& edgeCount) {
    for (const MeshBatch& mb : m.batches) {
        auto g = std::make_unique<GpuBatch>();
        g->color = QVector3D(mb.color[0], mb.color[1], mb.color[2]);
        g->indexCount = int(mb.indices.size());
        g->vao.create();
        g->vao.bind();
        g->vbo.create();
        g->vbo.bind();
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(mb.vertices.size() * sizeof(float)), mb.vertices.data(), GL_STATIC_DRAW);
        g->ibo.create();
        g->ibo.bind();
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(mb.indices.size() * sizeof(uint32_t)), mb.indices.data(),
                     GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), nullptr);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float),
                              reinterpret_cast<void*>(3 * sizeof(float)));
        g->vao.release();
        batches.push_back(std::move(g));
    }

    if (!m.edges.empty()) {
        edgeVao.create();
        edgeVao.bind();
        edgeVbo.create();
        edgeVbo.bind();
        const size_t lineBytes = m.edges.size() * sizeof(float);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(lineBytes + m.edgeFacing.size()), nullptr, GL_STATIC_DRAW);
        glBufferSubData(GL_ARRAY_BUFFER, 0, GLsizeiptr(lineBytes), m.edges.data());
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), nullptr);
        if (!m.edgeFacing.empty()) {
            glBufferSubData(GL_ARRAY_BUFFER, GLintptr(lineBytes), GLsizeiptr(m.edgeFacing.size()), m.edgeFacing.data());
            for (GLuint k = 0; k < 2; ++k) {
                glEnableVertexAttribArray(1 + k);
                glVertexAttribPointer(1 + k, 4, GL_BYTE, GL_TRUE, 8, reinterpret_cast<void*>(uintptr_t(lineBytes + k * 4)));
            }
        }
        edgeVao.release();
        edgeCount = int(m.edges.size() / 3);
    }
}

QVector3D Viewport::cameraAxis(int i) const {
    static const QVector3D axes[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    return orientation_.rotatedVector(axes[i]);
}

QVector3D Viewport::eyePosition() const { return target_ + cameraAxis(2) * distance_; }

QMatrix4x4 Viewport::viewMatrix() const {
    QMatrix4x4 v;
    v.lookAt(eyePosition(), target_, cameraAxis(1));
    return v;
}

void Viewport::clipPlanes(float& nearP, float& farP) const {
    QVector3D centre;
    float radius;
    sceneSphere(centre, radius);  // the background part must not be cut off either
    if (!perspective_) {
        // Orthographic: depth of the model centre along the view axis; the near plane may sit behind the eye.
        const float depth = QVector3D::dotProduct(centre - eyePosition(), -cameraAxis(2));
        nearP = depth - radius * 1.5f;
        farP = depth + radius * 1.5f;
        return;
    }
    const float eyeToCenter = (eyePosition() - centre).length();
    farP = eyeToCenter + radius * 1.5f;
    nearP = std::max(farP * 1e-4f, eyeToCenter - radius * 1.5f);
}

QMatrix4x4 Viewport::projMatrix() const {
    float n, f;
    clipPlanes(n, f);
    QMatrix4x4 p;
    const float aspect = float(width()) / float(std::max(height(), 1));
    if (perspective_) {
        p.perspective(kFov, aspect, n, f);
    } else {
        // Same visible height at the target plane as the perspective view, so toggling keeps the framing.
        const float halfH = distance_ * std::tan(qDegreesToRadians(kFov * 0.5f));
        p.ortho(-halfH * aspect, halfH * aspect, -halfH, halfH, n, f);
    }
    return p;
}

void Viewport::setPerspectiveEnabled(bool on) {
    if (perspective_ == on) return;
    perspective_ = on;
    wheelValid_ = false;
    update();
}

void Viewport::fitValues(QVector3D& target, float& distance) const {
    // Fits the open model; only when no model is open, the background parts.
    const bool refOnly = !model_ && refShown();
    target = refOnly ? refCenter_ : center_;
    distance = (refOnly ? refRadius_ : radius_) / std::sin(qDegreesToRadians(kFov * 0.5f)) * 1.05f;
}

void Viewport::fitToView() {
    viewAnim_.stop();
    wheelValid_ = false;
    fitValues(target_, distance_);
    emit orientationChanged(orientation_);
    update();
}

void Viewport::goHome() {
    orientation_ = isoOrientation(upAxis_);
    fitToView();
}

void Viewport::setViewDirection(const QVector3D& towardsCamera) {
    const QVector3D back = towardsCamera.normalized();
    QVector3D hint = upAxis_;
    if (std::abs(QVector3D::dotProduct(back, upAxis_)) > 0.999f) {  // straight from above or below (along Z: Y points up)
        hint = QVector3D(0.f, 0.f, 0.f);
        hint[(axisIndex(upAxis_) + 2) % 3] = 1.f;
    }
    const QVector3D right = QVector3D::crossProduct(hint, back).normalized();
    const QVector3D up = QVector3D::crossProduct(back, right);
    // Turns there smoothly (like the view cube of NX), ending fitted to the model.
    QVector3D target;
    float distance;
    fitValues(target, distance);
    turnTo(QQuaternion::fromAxes(right, up, back).normalized(), target, distance);
}

void Viewport::turnTo(const QQuaternion& orientation, const QVector3D& target, float distance) {
    viewAnim_.stop();
    animFromQ_ = orientation_;
    animToQ_ = orientation;
    animFromT_ = target_;
    animToT_ = target;
    animFromD_ = distance_;
    animToD_ = distance;
    viewAnim_.start();
}

void Viewport::changeUpAxis(const QVector3D& up) {
    if (up == upAxis_) return;
    upAxis_ = up;
    emit upAxisChanged(upAxis_);
}

void Viewport::setUpAxis(const QVector3D& up) {
    changeUpAxis(up);
    QVector3D target;
    float distance;
    fitValues(target, distance);
    turnTo(isoOrientation(upAxis_), target, distance);
}

void Viewport::settleRoll(bool smooth) {
    if (!rolled_) return;
    rolled_ = false;
    if (!controls_.turntable) return;  // free rotation: any angle is as good as another
    // Rolled until an axis points (almost) straight up or down on the screen: stand the model exactly on that axis and
    // orbit around it from now on. The current up axis is preferred. Axes that point at the viewer do not count.
    QVector3D best(0.f, 0.f, 0.f);
    float bestAngle = 12.f;
    for (int a = 0; a < 3; ++a) {
        QVector3D axis(0.f, 0.f, 0.f);
        axis[a] = 1.f;
        const float x = QVector3D::dotProduct(axis, cameraAxis(0)), y = QVector3D::dotProduct(axis, cameraAxis(1));
        const float angle = float(qRadiansToDegrees(std::atan2(std::abs(x), std::abs(y))));
        if (std::hypot(x, y) < 0.3f || angle >= bestAngle) continue;
        // In a tilted view another axis can be a little closer to vertical than the one the model stands on.
        const bool current = a == axisIndex(upAxis_);
        best = current ? (y * upAxis_[a] < 0.f ? -upAxis_ : upAxis_) : (y < 0.f ? -axis : axis);
        if (current) break;
        bestAngle = angle;
    }
    if (best.isNull()) return;
    changeUpAxis(best);
    const QVector3D back = cameraAxis(2);
    const QVector3D right = QVector3D::crossProduct(best, back).normalized();
    const QQuaternion upright = QQuaternion::fromAxes(right, QVector3D::crossProduct(back, right), back).normalized();
    if (smooth) {
        turnTo(upright, target_, distance_);
    } else {
        orientation_ = upright;
        emit orientationChanged(orientation_);
    }
}

void Viewport::drawMeshes(const QMatrix4x4& mvp, const QMatrix4x4& view, bool transparentPass) {
    if (transparentPass && transparentCount_ == 0) return;
    meshProg_.bind();
    meshProg_.setUniformValue("uMvp", mvp);
    meshProg_.setUniformValue("uNormalMat", view.normalMatrix());
    meshProg_.setUniformValue("uAlpha", transparentPass ? 0.25f : 1.f);
    const char want = transparentPass ? 2 : 0;
    if ((hiddenCount_ == 0 && transparentCount_ == 0) || !model_) {  // all parts solid: one draw per colour
        for (auto& g : gpu_) {
            meshProg_.setUniformValue("uColor", g->color);
            g->vao.bind();
            glDrawElements(GL_TRIANGLES, g->indexCount, GL_UNSIGNED_INT, nullptr);
            g->vao.release();
        }
    } else {  // some parts hidden or transparent: draw the wanted parts one by one
        for (size_t i = 0; i < model_->parts.size(); ++i) {
            if (hidden_[i] != want) continue;
            for (const PartRange& r : model_->parts[i].ranges) {
                GpuBatch& g = *gpu_[size_t(r.batch)];
                meshProg_.setUniformValue("uColor", g.color);
                g.vao.bind();
                glDrawElements(GL_TRIANGLES, int(r.count), GL_UNSIGNED_INT,
                               reinterpret_cast<void*>(uintptr_t(r.start) * sizeof(uint32_t)));
                g.vao.release();
            }
        }
    }
    meshProg_.setUniformValue("uAlpha", 1.f);
    meshProg_.release();
}

// The colour of a selected part.
static QVector3D highlighted(const QVector3D& color) { return color * 0.3f + QVector3D(1.f, 0.55f, 0.1f) * 0.7f; }

float Viewport::refAlpha(const RefMesh& r) const { return r.opacity < 0.f ? refOpacity_ : r.opacity; }

void Viewport::drawRefMeshes(const QMatrix4x4& mvp, const QMatrix4x4& view, RefPass pass) {
    if (!refHasSurfaces()) return;
    meshProg_.bind();
    meshProg_.setUniformValue("uMvp", mvp);
    meshProg_.setUniformValue("uNormalMat", view.normalMatrix());
    for (auto& r : refs_) {
        const float a = refAlpha(*r);
        const bool solid = a >= 0.995f;
        if ((pass == RefPass::Solid && !solid) || (pass == RefPass::SeeThrough && solid)) continue;
        meshProg_.setUniformValue("uAlpha", pass == RefPass::SeeThrough ? a : 1.f);
        const bool lit = r->lit && r->litParts.empty() && !transparentExport_;
        for (auto& g : r->gpu) {
            meshProg_.setUniformValue("uColor", lit ? highlighted(g->color) : g->color);
            g->vao.bind();
            glDrawElements(GL_TRIANGLES, g->indexCount, GL_UNSIGNED_INT, nullptr);
            g->vao.release();
        }
    }
    meshProg_.setUniformValue("uAlpha", 1.f);
    meshProg_.release();
}

bool Viewport::partBox(size_t part, QVector3D& lo, QVector3D& hi) {
    if (!model_ || part >= model_->parts.size() || part >= partBoxes_.size()) return false;
    if (!partBoxKnown_[part]) {
        constexpr float kInf = std::numeric_limits<float>::infinity();
        QVector3D a(kInf, kInf, kInf), b(-kInf, -kInf, -kInf);
        for (const PartRange& r : model_->parts[part].ranges) {
            if (r.batch < 0 || size_t(r.batch) >= model_->batches.size()) continue;
            const MeshBatch& m = model_->batches[size_t(r.batch)];
            for (uint32_t i = r.start; i < r.start + r.count && i < m.indices.size(); ++i) {
                const size_t v = size_t(m.indices[i]) * 6;  // position xyz, normal xyz
                if (v + 2 >= m.vertices.size()) continue;
                const QVector3D q(m.vertices[v], m.vertices[v + 1], m.vertices[v + 2]);
                a = QVector3D(std::min(a.x(), q.x()), std::min(a.y(), q.y()), std::min(a.z(), q.z()));
                b = QVector3D(std::max(b.x(), q.x()), std::max(b.y(), q.y()), std::max(b.z(), q.z()));
            }
        }
        partBoxes_[part] = {a, b};
        partBoxKnown_[part] = a.x() <= b.x() ? 1 : 2;
    }
    lo = partBoxes_[part].first;
    hi = partBoxes_[part].second;
    return partBoxKnown_[part] == 1;
}

void Viewport::skipBackEdges(const Model* m, bool seeThrough) {
    const bool skip = m && !m->edgeFacing.empty() && !(seeThrough && section_);
    lineProg_.setUniformValue("uSkipBack", skip);
    if (skip) lineProg_.setUniformValue("uEye", perspective_ ? QVector4D(eyePosition(), 1.f) : QVector4D(cameraAxis(2), 0.f));
}

void Viewport::drawEdges(EdgeSet set) {
    edgeVao_.bind();
    if ((hiddenCount_ == 0 && transparentCount_ == 0 && set == EdgeSet::All) || !model_) {
        glDrawArrays(GL_LINES, 0, edgeVertexCount_);
    } else {
        for (size_t i = 0; i < model_->parts.size(); ++i) {
            const Part& p = model_->parts[i];
            if (p.edgeCount == 0 || (i < hidden_.size() && hidden_[i] == 1)) continue;
            const bool lines = p.ranges.empty();  // a part made of lines only (2D drawing in a DXF)
            if (!lines && i < hidden_.size() && hidden_[i] == 2) continue;  // drawn with the see-through parts
            if ((set == EdgeSet::SurfaceEdges && lines) || (set == EdgeSet::LinesOnly && !lines)) continue;
            glDrawArrays(GL_LINES, GLint(p.edgeFirst), GLsizei(p.edgeCount));
        }
    }
    edgeVao_.release();
}

void Viewport::paintGL() {
    renderScene();
    if (probeShown_) {
        // The probed point: a small blue dot with a white ring, drawn over the model.
        const QVector3D ndc = (projMatrix() * viewMatrix()).map(probe_);
        if (ndc.z() > -1.f && ndc.z() < 1.f) {
            const QPointF c((ndc.x() + 1.f) * 0.5f * width(), (1.f - ndc.y()) * 0.5f * height());
            QPainter p(this);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(QPen(QColor(255, 255, 255, 230), 2.0));
            p.setBrush(QColor(10, 122, 224));
            p.drawEllipse(c, 4.5, 4.5);
        }
    }
    if (pivotShown_ && drag_ == Drag::Orbit) {
        // The point the orbit turns around: a small ring with a dot, drawn over the model.
        const QVector3D ndc = (projMatrix() * viewMatrix()).map(pivot_);
        if (ndc.z() > -1.f && ndc.z() < 1.f) {
            const QPointF c((ndc.x() + 1.f) * 0.5f * width(), (1.f - ndc.y()) * 0.5f * height());
            QPainter p(this);
            p.setRenderHint(QPainter::Antialiasing);
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(QColor(0, 0, 0, 140), 3.5));
            p.drawEllipse(c, 7.0, 7.0);
            p.setPen(QPen(QColor(255, 140, 26), 2.0));
            p.drawEllipse(c, 7.0, 7.0);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(255, 140, 26));
            p.drawEllipse(c, 2.2, 2.2);
        }
    }
}

void Viewport::renderScene() {
    if (pendingUpload_) uploadModel();
    if (refPendingUpload_) uploadRef();
    if (platesDirty_) uploadPlates();
    setClipUniforms(true);  // section view (no effect while it is off)

    const QVector3D top = dark_ ? QVector3D(0.17f, 0.19f, 0.23f) : QVector3D(0.96f, 0.97f, 0.99f);
    const QVector3D bottom = dark_ ? QVector3D(0.07f, 0.08f, 0.10f) : QVector3D(0.80f, 0.83f, 0.88f);
    if (transparentExport_) {
        glClearColor(0.f, 0.f, 0.f, 0.f);  // nothing behind the model: its edges blend into transparent pixels
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    } else {
        glClearColor(bottom.x(), bottom.y(), bottom.z(), 1.f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

        glDisable(GL_DEPTH_TEST);
        bgProg_.bind();
        bgProg_.setUniformValue("uTop", top);
        bgProg_.setUniformValue("uBottom", bottom);
        bgVao_.bind();
        glDrawArrays(GL_TRIANGLES, 0, 3);
        bgVao_.release();
        bgProg_.release();
        glEnable(GL_DEPTH_TEST);
    }

    // Line-only models (a 2D DXF drawing) have no triangles but must still be drawn.
    const bool linesOnly = gpu_.empty();
    bool ref = false;
    if (refShown())
        for (const auto& r : refs_) ref = ref || !r->gpu.empty() || r->edgeCount > 0;
    // Fully opaque background parts are drawn like normal parts, the see-through ones after everything solid.
    bool refSolid = false, refSeeThrough = false;
    if (ref)
        for (const auto& r : refs_) (refAlpha(*r) >= 0.995f ? refSolid : refSeeThrough) = true;
    if (linesOnly && edgeVertexCount_ == 0 && !ref) return;

    const QMatrix4x4 view = viewMatrix();
    const QMatrix4x4 mvp = projMatrix() * view;

    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(1.f, 1.f);
    drawMeshes(mvp, view);
    if (refSolid) drawRefMeshes(mvp, view, RefPass::Solid);
    // The selected parts are highlighted, also when they are transparent (selected with a right click or in the tree);
    // hidden parts are not. Selected parts inside a background part likewise (a whole background part: drawRefMeshes and
    // the see-through drawing below).
    const bool refLit = refShown() && std::any_of(refs_.begin(), refs_.end(), [](const auto& r) { return r->lit && !r->litParts.empty(); });
    if (!transparentExport_ && ((model_ && !highlight_.empty()) || refLit)) {
        glDepthFunc(GL_LEQUAL);
        meshProg_.bind();
        meshProg_.setUniformValue("uMvp", mvp);
        meshProg_.setUniformValue("uNormalMat", view.normalMatrix());
        auto drawLit = [&](const Model& m, std::vector<std::unique_ptr<GpuBatch>>& gpu, int part) {
            if (part < 0 || size_t(part) >= m.parts.size()) return;
            for (const PartRange& r : m.parts[size_t(part)].ranges) {
                if (r.batch < 0 || size_t(r.batch) >= gpu.size()) continue;
                GpuBatch& g = *gpu[size_t(r.batch)];
                meshProg_.setUniformValue("uColor", highlighted(g.color));
                g.vao.bind();
                glDrawElements(GL_TRIANGLES, int(r.count), GL_UNSIGNED_INT,
                               reinterpret_cast<void*>(uintptr_t(r.start) * sizeof(uint32_t)));
                g.vao.release();
            }
        };
        if (model_)
            for (int part : highlight_)
                if (size_t(part) >= hidden_.size() || hidden_[size_t(part)] != 1) drawLit(*model_, gpu_, part);
        if (refLit)
            for (auto& r : refs_)
                if (r->lit)
                    for (int part : r->litParts) drawLit(*r->model, r->gpu, part);
        meshProg_.release();
        glDepthFunc(GL_LESS);
    }
    glDisable(GL_POLYGON_OFFSET_FILL);
    if (section_) drawSectionCaps(mvp, view);  // the faces where solid parts are cut

    // Drawing lines (a DXF's 2D lines, which have no surfaces) next to 3D faces: they are not outlines of a surface, so they
    // take the contrasting colour like a line-only drawing and stay visible when edges are switched off.
    bool freeLines = false;
    if (!linesOnly && model_)
        for (const Part& p : model_->parts)
            if (p.ranges.empty() && p.edgeCount > 0) freeLines = true;
    // Draws lines once, or for the bigger snapshot picture several times, each shifted by one pixel: the core OpenGL
    // profile used here does not allow lines wider than one pixel (glLineWidth).
    auto thickLines = [&](auto&& draw) {
        if (exportEdgeWidth_ <= 1) {
            lineProg_.setUniformValue("uMvp", mvp);
            draw();
            return;
        }
        const int w = exportEdgeWidth_;
        for (int dy = 0; dy < w; ++dy) {
            for (int dx = 0; dx < w; ++dx) {
                QMatrix4x4 shift;
                shift.translate(2.f * (dx - (w - 1) * 0.5f) / float(exportSize_.width()),
                                2.f * (dy - (w - 1) * 0.5f) / float(exportSize_.height()));
                lineProg_.setUniformValue("uMvp", shift * mvp);
                draw();
            }
        }
    };
    // One background part's edges (a part without surfaces shows its lines even with edges off, or with its own edges
    // switched off).
    auto drawOneRefEdges = [&](RefMesh& r, float alpha) {
        if (r.edgeCount == 0 || (!r.gpu.empty() && (!showEdges_ || !r.edges))) return;
        lineProg_.bind();
        const QVector3D edgeColor = dark_ ? QVector3D(0.02f, 0.02f, 0.03f) : QVector3D(0.08f, 0.08f, 0.10f);
        const QVector3D lineColor = dark_ && !transparentExport_ ? QVector3D(0.86f, 0.89f, 0.95f) : QVector3D(0.10f, 0.12f, 0.16f);
        lineProg_.setUniformValue("uAlpha", alpha);
        lineProg_.setUniformValue("uColor", r.gpu.empty() ? lineColor : edgeColor);
        skipBackEdges(r.model.get(), alpha < 0.995f);
        thickLines([&] {
            r.edgeVao.bind();
            glDrawArrays(GL_LINES, 0, r.edgeCount);
            r.edgeVao.release();
        });
        skipBackEdges(nullptr);
        lineProg_.setUniformValue("uAlpha", 1.f);
        lineProg_.release();
    };
    if (refSolid)
        for (auto& r : refs_)
            if (refAlpha(*r) >= 0.995f) drawOneRefEdges(*r, 1.f);
    if ((showEdges_ || linesOnly || freeLines) && edgeVertexCount_ > 0) {
        lineProg_.bind();
        // Edges are dark outlines on the surfaces; drawing lines have no surfaces, so they take the contrasting colour.
        // The snapshot has no background and is usually pasted on white, so its drawings always get dark lines.
        const QVector3D lineColor = dark_ && !transparentExport_ ? QVector3D(0.86f, 0.89f, 0.95f) : QVector3D(0.10f, 0.12f, 0.16f);
        const QVector3D edgeColor = dark_ ? QVector3D(0.02f, 0.02f, 0.03f) : QVector3D(0.08f, 0.08f, 0.10f);
        auto drawSet = [&](EdgeSet set, const QVector3D& color) {
            lineProg_.setUniformValue("uColor", color);
            skipBackEdges(model_.get());
            thickLines([&] { drawEdges(set); });
            skipBackEdges(nullptr);
        };
        if (linesOnly) {
            drawSet(EdgeSet::All, lineColor);
        } else if (freeLines) {
            if (showEdges_) drawSet(EdgeSet::SurfaceEdges, edgeColor);
            drawSet(EdgeSet::LinesOnly, lineColor);
        } else {
            drawSet(EdgeSet::All, edgeColor);
        }
        lineProg_.release();
    }

    // The print plates before the see-through parts, so that these tint them like everything else behind them.
    if (!transparentExport_) {
        setClipUniforms(false);  // the print plates are never cut
        drawPlates(mvp);
        setClipUniforms(true);
    }

    // See-through parts (background parts below 100 % and the open model's transparent parts) look like tinted glass:
    // drawn from the farthest to the nearest, each shows only its front skin and the edges on that skin, and tints
    // everything already drawn behind it (the open model, other parts and their edges).
    struct Glass {
        RefMesh* ref;  // a background part, or nullptr for the open model's part below
        int part;
        float z;       // view-space depth of the nearest corner of its box (more negative = farther away)
    };
    // Sorted by the nearest corner, not the middle: a part that surrounds another (a mould around a body) then always
    // comes after it, so its tint lies over the inner part.
    auto nearestZ = [&](const QVector3D& lo, const QVector3D& hi) {
        float z = -std::numeric_limits<float>::infinity();
        for (int c = 0; c < 8; ++c)
            z = std::max(z, view.map(QVector3D(c & 1 ? hi.x() : lo.x(), c & 2 ? hi.y() : lo.y(), c & 4 ? hi.z() : lo.z())).z());
        return z;
    };
    std::vector<Glass> glass;
    if (refSeeThrough)
        for (auto& r : refs_) {
            if (refAlpha(*r) >= 0.995f || !r->model) continue;
            const Model& m = *r->model;
            glass.push_back({r.get(), -1, nearestZ(QVector3D(m.boundsMin[0], m.boundsMin[1], m.boundsMin[2]),
                                                   QVector3D(m.boundsMax[0], m.boundsMax[1], m.boundsMax[2]))});
        }
    if (transparentCount_ > 0 && model_)
        for (size_t i = 0; i < model_->parts.size() && i < hidden_.size(); ++i) {
            QVector3D lo, hi;
            if (hidden_[i] == 2 && partBox(i, lo, hi)) glass.push_back({nullptr, int(i), nearestZ(lo, hi)});
        }
    std::stable_sort(glass.begin(), glass.end(), [](const Glass& a, const Glass& b) { return a.z < b.z; });
    if (!glass.empty()) {
        const QVector3D edgeColor = dark_ ? QVector3D(0.02f, 0.02f, 0.03f) : QVector3D(0.08f, 0.08f, 0.10f);
        GLint target = 0, samples = 0, vp[4] = {0, 0, 0, 0};
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &target);
        glGetIntegerv(GL_SAMPLES, &samples);
        glGetIntegerv(GL_VIEWPORT, vp);
        const int x0 = vp[0], y0 = vp[1], x1 = vp[0] + vp[2], y1 = vp[1] + vp[3];
        const QSize need(x1, y1);
        // Copies the depth picture between two framebuffers, then binds `then` for drawing.
        auto copyDepth = [&](GLuint from, GLuint to, GLuint then) {
            glBindFramebuffer(GL_READ_FRAMEBUFFER, from);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, to);
            glBlitFramebuffer(x0, y0, x1, y1, x0, y0, x1, y1, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
            glBindFramebuffer(GL_FRAMEBUFFER, then);
        };
        // One see-through part, into the framebuffer that is bound: 1) the depth of its front skin only, 2) its colour
        // on that skin (the back and inner faces lie behind it and are left out), 3) the edges on that skin.
        // singlePass (into an empty picture of its own): one drawing that keeps only the nearest surface's colour, stored
        // premultiplied, instead of a depth drawing followed by a colour drawing.
        auto drawItem = [&](const Glass& g, bool frontSkin, bool singlePass = false) {
            const bool lit = g.ref && g.ref->lit && g.ref->litParts.empty() && !transparentExport_;
            // A selected background part is tinted in the highlight colour, and never so faint that it cannot be seen.
            const float alpha = !g.ref ? 0.25f : lit ? std::max(refAlpha(*g.ref), 0.4f) : refAlpha(*g.ref);
            auto surfaces = [&] {
                meshProg_.bind();
                meshProg_.setUniformValue("uMvp", mvp);
                meshProg_.setUniformValue("uNormalMat", view.normalMatrix());
                meshProg_.setUniformValue("uAlpha", alpha);
                if (g.ref) {
                    for (auto& b : g.ref->gpu) {
                        meshProg_.setUniformValue("uColor", lit ? highlighted(b->color) : b->color);
                        b->vao.bind();
                        glDrawElements(GL_TRIANGLES, b->indexCount, GL_UNSIGNED_INT, nullptr);
                        b->vao.release();
                    }
                } else {
                    for (const PartRange& r : model_->parts[size_t(g.part)].ranges) {
                        GpuBatch& b = *gpu_[size_t(r.batch)];
                        meshProg_.setUniformValue("uColor", b.color);
                        b.vao.bind();
                        glDrawElements(GL_TRIANGLES, int(r.count), GL_UNSIGNED_INT,
                                       reinterpret_cast<void*>(uintptr_t(r.start) * sizeof(uint32_t)));
                        b.vao.release();
                    }
                }
                meshProg_.setUniformValue("uAlpha", 1.f);
                meshProg_.release();
            };
            glEnable(GL_POLYGON_OFFSET_FILL);
            glPolygonOffset(1.f, 1.f);
            if (singlePass) {
                glBlendFuncSeparate(GL_SRC_ALPHA, GL_ZERO, GL_ONE, GL_ZERO);  // replace: the nearest surface wins
                glDepthMask(GL_TRUE);
                surfaces();
                glDepthMask(GL_FALSE);
                glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            } else {
                if (frontSkin) {
                    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
                    glDepthMask(GL_TRUE);
                    surfaces();
                }
                glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
                glDepthMask(GL_FALSE);
                glDepthFunc(GL_LEQUAL);
                surfaces();
                glDepthFunc(GL_LESS);
            }
            glDisable(GL_POLYGON_OFFSET_FILL);
            if (g.ref) {
                drawOneRefEdges(*g.ref, alpha);
            } else if (showEdges_) {
                const Part& p = model_->parts[size_t(g.part)];
                if (p.edgeCount > 0) {
                    lineProg_.bind();
                    lineProg_.setUniformValue("uColor", edgeColor);
                    lineProg_.setUniformValue("uAlpha", 0.75f);
                    skipBackEdges(model_.get(), true);
                    thickLines([&] {
                        edgeVao_.bind();
                        glDrawArrays(GL_LINES, GLint(p.edgeFirst), GLsizei(p.edgeCount));
                        edgeVao_.release();
                    });
                    skipBackEdges(nullptr);
                    lineProg_.setUniformValue("uAlpha", 1.f);
                    lineProg_.release();
                }
            }
        };

        // The screen area (framebuffer pixels x0, y0, x1, y1) a see-through part can cover: its box, projected.
        auto screenRect = [&](const Glass& g) {
            QVector3D lo, hi;
            if (g.ref) {
                const Model& m = *g.ref->model;
                lo = QVector3D(m.boundsMin[0], m.boundsMin[1], m.boundsMin[2]);
                hi = QVector3D(m.boundsMax[0], m.boundsMax[1], m.boundsMax[2]);
            } else if (!partBox(size_t(g.part), lo, hi)) {
                return std::array<int, 4>{x0, y0, x1, y1};
            }
            float ax = 1e9f, ay = 1e9f, bx = -1e9f, by = -1e9f;
            for (int c = 0; c < 8; ++c) {
                const QVector4D q = mvp * QVector4D(c & 1 ? hi.x() : lo.x(), c & 2 ? hi.y() : lo.y(), c & 4 ? hi.z() : lo.z(), 1.f);
                if (q.w() <= 1e-6f) return std::array<int, 4>{x0, y0, x1, y1};  // reaches behind the camera
                ax = std::min(ax, q.x() / q.w());
                bx = std::max(bx, q.x() / q.w());
                ay = std::min(ay, q.y() / q.w());
                by = std::max(by, q.y() / q.w());
            }
            const int pad = 2 + exportEdgeWidth_;  // thick snapshot lines reach a little further
            auto px = [&](float ndc, int from, int size) { return from + int(std::floor((ndc * 0.5f + 0.5f) * float(size))); };
            return std::array<int, 4>{std::clamp(px(ax, vp[0], vp[2]) - pad, x0, x1), std::clamp(px(ay, vp[1], vp[3]) - pad, y0, y1),
                                      std::clamp(px(bx, vp[0], vp[2]) + pad + 1, x0, x1),
                                      std::clamp(px(by, vp[1], vp[3]) + pad + 1, y0, y1)};
        };

        // Several parts: each into its own picture, combined point by point (exact, also for parts inside each other).
        // Up to 7 pictures; with more parts, neighbours in the far-to-near order share one. Copies, clears and the
        // combining only touch the screen area each part covers.
        auto layered = [&]() -> bool {
            if (!glassProgOk_ || glassLayersFailed_) return false;
            const size_t n = std::min(glass.size(), size_t(7));
            if (!glassScratch_ || glassScratch_->size() != need || glassScratchSamples_ != samples) {
                releaseGlassLayers();
                QOpenGLFramebufferObjectFormat f;
                f.setAttachment(QOpenGLFramebufferObject::CombinedDepthStencil);
                f.setSamples(samples);
                glassScratch_ = std::make_unique<QOpenGLFramebufferObject>(need, f);
                glassScratchSamples_ = samples;
                glBindFramebuffer(GL_FRAMEBUFFER, GLuint(target));
            }
            if (!glassScratch_->isValid()) return false;
            while (glGetError() != GL_NO_ERROR) {}
            while (glassLayers_.size() < n) {
                GlassLayer l;
                glGenTextures(1, &l.color);
                glBindTexture(GL_TEXTURE_2D, l.color);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, need.width(), need.height(), 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
                glGenTextures(1, &l.depth);
                glBindTexture(GL_TEXTURE_2D, l.depth);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, need.width(), need.height(), 0, GL_DEPTH_STENCIL,
                             GL_UNSIGNED_INT_24_8, nullptr);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE);
                glBindTexture(GL_TEXTURE_2D, 0);
                glGenFramebuffers(1, &l.fbo);
                glBindFramebuffer(GL_FRAMEBUFFER, l.fbo);
                glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, l.color, 0);
                glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, l.depth, 0);
                const bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
                glBindFramebuffer(GL_FRAMEBUFFER, GLuint(target));
                glassLayers_.push_back(l);
                if (!complete) {
                    glassLayersFailed_ = true;
                    releaseGlassLayers();
                    return false;
                }
            }
            const GLuint scratch = glassScratch_->handle();
            glEnable(GL_BLEND);
            glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            std::array<std::array<int, 4>, 7> rects{};
            std::array<int, 4> all{x1, y1, x0, y0};  // union of the areas, for the combining
            glEnable(GL_SCISSOR_TEST);
            for (size_t k = 0; k < n; ++k) {
                const size_t first = k * glass.size() / n, last = (k + 1) * glass.size() / n;
                std::array<int, 4> r{x1, y1, x0, y0};
                for (size_t i = first; i < last; ++i) {
                    const auto a = screenRect(glass[i]);
                    r = {std::min(r[0], a[0]), std::min(r[1], a[1]), std::max(r[2], a[2]), std::max(r[3], a[3])};
                }
                if (r[0] >= r[2] || r[1] >= r[3]) r = {x0, y0, x0, y0};  // off screen: an empty area
                rects[k] = r;
                all = {std::min(all[0], r[0]), std::min(all[1], r[1]), std::max(all[2], r[2]), std::max(all[3], r[3])};
                if (r[0] >= r[2]) continue;
                glScissor(r[0], r[1], r[2] - r[0], r[3] - r[1]);
                auto copyArea = [&](GLuint from, GLuint to, GLbitfield what) {
                    glBindFramebuffer(GL_READ_FRAMEBUFFER, from);
                    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, to);
                    glBlitFramebuffer(r[0], r[1], r[2], r[3], r[0], r[1], r[2], r[3], what, GL_NEAREST);
                    glBindFramebuffer(GL_FRAMEBUFFER, scratch);
                };
                glBindFramebuffer(GL_FRAMEBUFFER, scratch);
                glClearColor(0.f, 0.f, 0.f, 0.f);  // starts empty: the picture holds premultiplied colour
                glClear(GL_COLOR_BUFFER_BIT);
                for (size_t i = first; i < last; ++i) {
                    copyArea(GLuint(target), scratch, GL_DEPTH_BUFFER_BIT);  // the solid parts' depth, without other glass
                    drawItem(glass[i], true, last - first == 1);
                }
                glBindFramebuffer(GL_READ_FRAMEBUFFER, scratch);
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, glassLayers_[k].fbo);
                glBlitFramebuffer(r[0], r[1], r[2], r[3], r[0], r[1], r[2], r[3], GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT,
                                  GL_NEAREST);
            }
            glDisable(GL_SCISSOR_TEST);
            glBindFramebuffer(GL_FRAMEBUFFER, GLuint(target));
            glDepthMask(GL_TRUE);
            if (glGetError() != GL_NO_ERROR) {  // nothing was drawn into the view yet, so the simpler way can still run
                glassLayersFailed_ = true;
                releaseGlassLayers();
                return false;
            }
            if (all[0] >= all[2] || all[1] >= all[3]) {  // every part is off screen
                glDisable(GL_BLEND);
                return true;
            }
            glDisable(GL_DEPTH_TEST);
            glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            glEnable(GL_SCISSOR_TEST);
            glScissor(all[0], all[1], all[2] - all[0], all[3] - all[1]);
            glassProg_.bind();
            glassProg_.setUniformValue("uCount", int(n));
            for (int k = 0; k < 7; ++k) {
                const auto& r = rects[size_t(std::min(size_t(k), n - 1))];
                glUniform4i(glassProg_.uniformLocation(QString("uRect[%1]").arg(k).toLatin1().constData()), r[0], r[1], r[2], r[3]);
                const GlassLayer& l = glassLayers_[std::min(size_t(k), n - 1)];
                glActiveTexture(GLenum(GL_TEXTURE0 + 2 * k));
                glBindTexture(GL_TEXTURE_2D, l.color);
                glActiveTexture(GLenum(GL_TEXTURE0 + 2 * k + 1));
                glBindTexture(GL_TEXTURE_2D, l.depth);
                glassProg_.setUniformValue(QString("uC%1").arg(k).toLatin1().constData(), 2 * k);
                glassProg_.setUniformValue(QString("uD%1").arg(k).toLatin1().constData(), 2 * k + 1);
            }
            bgVao_.bind();
            glDrawArrays(GL_TRIANGLES, 0, 3);
            bgVao_.release();
            glassProg_.release();
            glDisable(GL_SCISSOR_TEST);
            for (int u = 13; u >= 0; --u) {
                glActiveTexture(GLenum(GL_TEXTURE0 + u));
                glBindTexture(GL_TEXTURE_2D, 0);
            }
            glEnable(GL_DEPTH_TEST);
            glDisable(GL_BLEND);
            return true;
        };

        if (glass.size() == 1) {
            glEnable(GL_BLEND);
            // Colour blends by the part's opacity; the picture's own alpha is combined the "over" way, so the snapshot
            // with a transparent background gets correct (premultiplied) pixels and solid parts behind stay opaque.
            glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            drawItem(glass[0], true);
        } else if (!layered()) {
            // Simpler way: the parts one after another, farthest first, the solid parts' depth put back after each.
            glEnable(GL_BLEND);
            glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            if (!glassDepth_ || glassDepth_->size() != need || glassDepthSamples_ != samples) {
                QOpenGLFramebufferObjectFormat f;
                f.setAttachment(QOpenGLFramebufferObject::CombinedDepthStencil);
                f.setSamples(samples);
                glassDepth_ = std::make_unique<QOpenGLFramebufferObject>(need, f);
                glassDepthSamples_ = samples;
                glBindFramebuffer(GL_FRAMEBUFFER, GLuint(target));
            }
            while (glGetError() != GL_NO_ERROR) {}
            if (glassDepth_->isValid()) copyDepth(GLuint(target), glassDepth_->handle(), GLuint(target));
            const bool frontSkin = glassDepth_->isValid() && glGetError() == GL_NO_ERROR;  // else: parts drawn whole
            if (!frontSkin) glassDepth_.reset();
            for (size_t gi = 0; gi < glass.size(); ++gi) {
                drawItem(glass[gi], frontSkin);
                if (frontSkin && gi + 1 < glass.size()) copyDepth(glassDepth_->handle(), GLuint(target), GLuint(target));
            }
        }
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }
}

QVector3D Viewport::unproject(const QPoint& pos, float ndcZ) const {
    const float x = 2.f * (float(pos.x()) + 0.5f) / float(width()) - 1.f;
    const float y = 1.f - 2.f * (float(pos.y()) + 0.5f) / float(height());
    bool ok = false;
    const QMatrix4x4 inv = (projMatrix() * viewMatrix()).inverted(&ok);
    return ok ? inv.map(QVector3D(x, y, ndcZ)) : target_;
}

bool Viewport::pickPoint(const QPoint& pos, QVector3D& world, int* part, bool includeTransparent, int* ref) {
    // The background part is never picked as a part, but its surface counts for orbiting and zooming (part == nullptr).
    const bool refDepth = refShown() && refHasSurfaces();
    if (part) *part = -1;
    if (ref) *ref = -1;
    if (gpu_.empty() && !(refDepth && (!part || ref))) return false;
    makeCurrent();
    const qreal dpr = devicePixelRatioF();
    const QSize px(int(width() * dpr), int(height() * dpr));
    if (!pickFbo_ || pickFbo_->size() != px) {
        QOpenGLFramebufferObjectFormat f;
        f.setAttachment(QOpenGLFramebufferObject::CombinedDepthStencil);
        pickFbo_ = std::make_unique<QOpenGLFramebufferObject>(px, f);
        pickFbo_->addColorAttachment(px, GL_RGBA32F);  // the surface point itself, as numbers
    }
    const int x = std::clamp(int(pos.x() * dpr), 0, px.width() - 1);
    const int y = std::clamp(px.height() - 1 - int(pos.y() * dpr), 0, px.height() - 1);

    setClipUniforms(true);  // what the section view cut away cannot be clicked
    pickFbo_->bind();
    glViewport(0, 0, px.width(), px.height());
    glEnable(GL_SCISSOR_TEST);
    glScissor(x, y, 1, 1);
    // The depth pass also stores the surface point (second picture): the depth alone, read at one device pixel, is half a
    // pixel off the cursor at display scales like 125 %, which on a slanted face gives a point off the surface.
    const GLenum bufs[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
    glDrawBuffers(part ? 1 : 2, bufs);
    glClearColor(0.f, 0.f, 0.f, 0.f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    const QMatrix4x4 view = viewMatrix();
    const QMatrix4x4 mvp = projMatrix() * view;
    uint32_t id = 0;
    const size_t partCount = model_ ? model_->parts.size() : 0;
    if (part) {
        // Flat-colour pass where each part's colour encodes its index (background parts come after the model's parts)
        lineProg_.bind();
        lineProg_.setUniformValue("uMvp", mvp);
        auto setId = [&](uint32_t k) {
            lineProg_.setUniformValue("uColor", QVector3D(float(k & 255) / 255.f, float((k >> 8) & 255) / 255.f,
                                                          float((k >> 16) & 255) / 255.f));
        };
        auto readId = [&] {
            unsigned char rgba[4] = {0, 0, 0, 0};
            glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
            return uint32_t(rgba[0]) | (uint32_t(rgba[1]) << 8) | (uint32_t(rgba[2]) << 16);
        };
        for (size_t i = 0; i < partCount; ++i) {
            // Hidden parts cannot be clicked; transparent ones only with a right click.
            if (i < hidden_.size() && (hidden_[i] == 1 || (hidden_[i] == 2 && !includeTransparent))) continue;
            setId(uint32_t(i) + 1);
            for (const PartRange& r : model_->parts[i].ranges) {
                GpuBatch& g = *gpu_[size_t(r.batch)];
                g.vao.bind();
                glDrawElements(GL_TRIANGLES, int(r.count), GL_UNSIGNED_INT,
                               reinterpret_cast<void*>(uintptr_t(r.start) * sizeof(uint32_t)));
                g.vao.release();
            }
        }
        // An opaque background part hides the parts behind it from clicks; see-through ones let clicks pass and are only
        // found where nothing else is.
        auto drawRefIds = [&](bool solid) {
            for (size_t i = 0; i < refs_.size(); ++i) {
                if ((refAlpha(*refs_[i]) >= 0.995f) != solid) continue;
                setId(uint32_t(partCount + i) + 1);
                for (auto& g : refs_[i]->gpu) {
                    g->vao.bind();
                    glDrawElements(GL_TRIANGLES, g->indexCount, GL_UNSIGNED_INT, nullptr);
                    g->vao.release();
                }
            }
        };
        if (refDepth) drawRefIds(true);
        id = readId();
        if (refDepth && ref && id == 0) {
            drawRefIds(false);
            id = readId();
        }
        lineProg_.release();
    } else {
        drawMeshes(mvp, view);
        if (refDepth) drawRefMeshes(mvp, view, RefPass::All);
        if (section_) drawSectionCaps(mvp, view);  // the filled cut faces count (probe, orbit pivot, zoom)
    }
    float depth = 1.f;
    glReadPixels(x, y, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &depth);
    float surface[4] = {0.f, 0.f, 0.f, 0.f};
    if (!part) {
        glReadBuffer(GL_COLOR_ATTACHMENT1);
        glReadPixels(x, y, 1, 1, GL_RGBA, GL_FLOAT, surface);
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        glDrawBuffers(1, bufs);
    }
    glDisable(GL_SCISSOR_TEST);
    pickFbo_->release();
    doneCurrent();

    if (depth >= 1.f) return false;
    if (part && id > 0 && id <= partCount) *part = int(id) - 1;
    if (ref && id > partCount && id - partCount <= refs_.size()) *ref = int(id - partCount) - 1;
    if (surface[3] > 0.5f) world = QVector3D(surface[0], surface[1], surface[2]);
    else world = unproject(pos, depth * 2.f - 1.f);
    return true;
}

// The file plate under the cursor: intersect the cursor ray with each plate's plane and test the point against its outline.
int Viewport::plateAt(const QPoint& pos) const {
    const QVector3D a = unproject(pos, -1.f), b = unproject(pos, 1.f);
    for (const PlateOutline& pl : plates_) {
        if (pl.fileIndex < 0 || pl.pts.size() < 3 || std::abs(b.z() - a.z()) < 1e-9f) continue;
        const float t = (pl.z - a.z()) / (b.z() - a.z());
        const float x = a.x() + t * (b.x() - a.x()), y = a.y() + t * (b.y() - a.y());
        bool inside = false;
        for (size_t i = 0, j = pl.pts.size() - 1; i < pl.pts.size(); j = i++) {
            const QVector2D& pi = pl.pts[i];
            const QVector2D& pj = pl.pts[j];
            if (((pi.y() > y) != (pj.y() > y)) && (x < (pj.x() - pi.x()) * (y - pi.y()) / (pj.y() - pi.y()) + pi.x()))
                inside = !inside;
        }
        if (inside) return pl.fileIndex;
    }
    return -1;
}

void Viewport::selectAt(const QPoint& pos, bool add) {
    QVector3D w;
    int part = -1, ref = -1;
    pickPoint(pos, w, &part, false, &ref);
    if (add) {
        if (part >= 0 || ref >= 0) emit addClicked(part, ref);
        return;
    }
    if (part < 0 && ref >= 0) {
        emit backgroundClicked(ref);
        return;
    }
    selectPart(part);
    if (part >= 0) {
        emit partClicked(part, pos);
    } else {  // nothing solid under the cursor: maybe a print plate
        const int plate = plateAt(pos);
        if (plate >= 0) emit plateClicked(plate, pos);
    }
}

void Viewport::selectPart(int part) {
    if (!model_ || part >= int(model_->parts.size())) part = -1;
    setSelection(part >= 0 ? std::vector<int>{part} : std::vector<int>{}, {});
    emit partSelected(part);
}

void Viewport::setSelection(const std::vector<int>& parts, const std::vector<RefSelection>& refs) {
    highlight_.clear();
    for (int p : parts)
        if (model_ && p >= 0 && size_t(p) < model_->parts.size()) highlight_.push_back(p);
    selected_ = highlight_.size() == 1 && refs.empty() ? highlight_[0] : -1;
    for (auto& r : refs_) {
        const auto it = std::find_if(refs.begin(), refs.end(), [&](const RefSelection& s) { return s.model == r->model; });
        r->lit = it != refs.end();
        r->litParts = r->lit ? it->parts : std::vector<int>{};
    }
    update();
}

bool Viewport::matches(const Binding& b, QMouseEvent* e) const {
    return e->button() == b.button && (e->modifiers() & kModMask) == Qt::KeyboardModifiers(b.modifier);
}

void Viewport::rotateAbout(const QVector3D& p, const QQuaternion& r) {
    orientation_ = (r * orientation_).normalized();
    target_ = p + r.rotatedVector(target_ - p);
    emit orientationChanged(orientation_);
}

void Viewport::scaleAbout(const QVector3D& p, float factor) {
    QVector3D centre;
    float radius;
    sceneSphere(centre, radius);
    const float newDist = std::clamp(distance_ * factor, radius * 1e-3f, radius * 1e3f);
    const float f = newDist / distance_;
    target_ = p + (target_ - p) * f;
    distance_ = newDist;
    update();
}

void Viewport::mousePressEvent(QMouseEvent* e) {
    clearProbe();
    emit pressed();
    viewAnim_.stop();  // the user takes over from a view cube turn
    wheelValid_ = false;
    const auto held = e->modifiers() & kModMask;
    if (e->button() == Qt::LeftButton && (held == 0 || held == Qt::ControlModifier)) {
        pressPos_ = e->pos();
        leftPressed_ = true;
        leftAdds_ = held == Qt::ControlModifier;  // Ctrl + click (without dragging) adds to the selection
    }
    if (e->button() == Qt::RightButton && (e->modifiers() & kModMask) == 0) {  // a click (not a drag) opens a menu
        rightPressPos_ = e->pos();
        rightPressed_ = true;
    }
    if (drag_ != Drag::None) return;
    Drag mode = Drag::None;
    if (matches(controls_.pan, e)) mode = Drag::Pan;
    else if (matches(controls_.orbit, e)) mode = Drag::Orbit;
    else if (matches(controls_.zoom, e)) mode = Drag::Zoom;
    else if (matches(controls_.roll, e)) mode = Drag::Roll;
    else return;
    dragButton_ = e->button();
    beginDrag(mode, e->pos());
}

// Starts (or switches to) a drag mode at `pos`: the point under the cursor becomes the pivot of an orbit or the depth of a pan.
void Viewport::beginDrag(Drag mode, const QPoint& pos) {
    if (mode != Drag::Roll) settleRoll(false);  // Ctrl released while the button is held: goes on as an orbit
    drag_ = mode;
    last_ = pos;
    pivotShown_ = false;
    QVector3D hit;
    const bool found = drag_ != Drag::Zoom && drag_ != Drag::Roll && pickPoint(pos, hit);
    if (drag_ == Drag::Orbit) {
        pivot_ = found ? hit : center_;
        orbitSign_ = QVector3D::dotProduct(cameraAxis(1), upAxis_) < 0.f ? -1.f : 1.f;
    } else if (drag_ == Drag::Pan) {
        panDepth_ = found ? std::max(QVector3D::dotProduct(hit - eyePosition(), -cameraAxis(2)), distance_ * 1e-3f)
                          : distance_;
    }
}

void Viewport::mouseMoveEvent(QMouseEvent* e) {
    if (drag_ == Drag::None) return;
    // Pressing or releasing Shift/Ctrl/Alt while the button is held switches between orbit, pan and zoom, like in
    // SolidWorks: the mode is the binding of the held button with the modifiers held right now.
    if (dragButton_ != Qt::NoButton && (e->buttons() & dragButton_)) {
        const Qt::KeyboardModifiers mods = e->modifiers() & kModMask;
        auto fits = [&](const Binding& b) { return b.button == dragButton_ && Qt::KeyboardModifiers(b.modifier) == mods; };
        Drag wanted = Drag::None;
        if (fits(controls_.pan)) wanted = Drag::Pan;
        else if (fits(controls_.orbit)) wanted = Drag::Orbit;
        else if (fits(controls_.zoom)) wanted = Drag::Zoom;
        else if (fits(controls_.roll)) wanted = Drag::Roll;
        if (wanted != Drag::None && wanted != drag_) {
            beginDrag(wanted, e->pos());
            return;  // the next move continues in the new mode, without a jump
        }
    }
    const QPoint prev = last_;
    const QPoint d = e->pos() - last_;
    last_ = e->pos();
    switch (drag_) {
    case Drag::Roll: {
        // Turns the view around the line of sight through the middle of the view, like turning a dial: the angle the
        // cursor moved around the centre of the view is the angle the picture turns, in the same direction.
        const QPointF c(width() * 0.5, height() * 0.5);
        const QPointF a = QPointF(prev) - c, b = QPointF(e->pos()) - c;
        if (std::hypot(a.x(), a.y()) < 8.0 || std::hypot(b.x(), b.y()) < 8.0) return;  // too close to the centre
        // Screen y points down, so this angle grows clockwise on the screen.
        float deg = float(qRadiansToDegrees(std::atan2(b.y(), b.x()) - std::atan2(a.y(), a.x())));
        if (deg > 180.f) deg -= 360.f;
        if (deg < -180.f) deg += 360.f;
        // The camera turns the opposite way to the picture; turning about the target keeps the middle of the view fixed.
        rotateAbout(target_, QQuaternion::fromAxisAndAngle(cameraAxis(2), deg));
        rolled_ = true;
        break;
    }
    case Drag::Orbit: {
        const float k = 0.4f;
        // Turntable: sideways turns around the up axis (Z unless changed) through the pivot, up/down tilts about the screen's
        // horizontal axis. Free: both about screen axes, which slowly tips the model when the mouse moves in circles.
        const QVector3D yawAxis = controls_.turntable ? upAxis_ * orbitSign_ : cameraAxis(1);
        const QQuaternion r = QQuaternion::fromAxisAndAngle(yawAxis, -d.x() * k) *
                              QQuaternion::fromAxisAndAngle(cameraAxis(0), -d.y() * k);
        rotateAbout(pivot_, r);
        pivotShown_ = true;
        break;
    }
    case Drag::Pan: {
        const float wpp = 2.f * (perspective_ ? panDepth_ : distance_) * std::tan(qDegreesToRadians(kFov * 0.5f)) /
                          float(std::max(height(), 1));
        target_ += (-cameraAxis(0) * float(d.x()) + cameraAxis(1) * float(d.y())) * wpp;
        break;
    }
    case Drag::Zoom:
        scaleAbout(target_, std::exp(d.y() * 0.005f));
        return;
    default:
        break;
    }
    update();
}

void Viewport::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton && leftPressed_) {
        leftPressed_ = false;
        if ((e->pos() - pressPos_).manhattanLength() < 4) selectAt(e->pos(), leftAdds_);
    }
    if (e->button() == Qt::RightButton && rightPressed_) {
        rightPressed_ = false;
        if ((e->pos() - rightPressPos_).manhattanLength() < 4) {
            QVector3D world;
            int part = -1, ref = -1;
            // Like a left click the right click passes through transparent parts, so the solid parts behind them can be
            // reached. Only where nothing solid is behind it does it reach the transparent part itself (to make it solid).
            if (!pickPoint(e->pos(), world, &part, false, &ref)) part = -1;
            if (part < 0 && model_ && transparentCount_ > 0 && !pickPoint(e->pos(), world, &part, true)) part = -1;
            if (part < 0 && ref >= 0) emit backgroundContextRequested(ref, e->pos());
            else emit contextRequested(part, e->pos());
        }
    }
    if (e->button() == dragButton_) {
        drag_ = Drag::None;
        dragButton_ = Qt::NoButton;
        settleRoll(true);
        if (pivotShown_) update();  // remove the pivot marker
        pivotShown_ = false;
    }
}

void Viewport::wheelEvent(QWheelEvent* e) {
    viewAnim_.stop();
    float steps = float(e->angleDelta().y()) / 120.f;
    if (controls_.invertWheel) steps = -steps;
    const QPoint pos = e->position().toPoint();

    QVector3D p;
    if (wheelValid_ && pos == wheelPos_ && wheelTimer_.elapsed() < 1500) {
        p = wheelPoint_;  // same cursor position as the last wheel step: the point stayed under the cursor
    } else {
        if (!pickPoint(pos, p)) {
            // No surface under the cursor: use the cursor ray at the depth of the view target
            const QVector3D a = unproject(pos, -1.f), b = unproject(pos, 1.f);
            const QVector3D n = cameraAxis(2);
            const float denom = QVector3D::dotProduct(b - a, n);
            const float t = std::abs(denom) > 1e-9f ? QVector3D::dotProduct(target_ - a, n) / denom : 0.f;
            p = a + (b - a) * t;
        }
        wheelPos_ = pos;
        wheelPoint_ = p;
        wheelValid_ = true;
    }
    wheelTimer_.restart();
    scaleAbout(p, std::pow(0.88f, steps));
    e->accept();
}
