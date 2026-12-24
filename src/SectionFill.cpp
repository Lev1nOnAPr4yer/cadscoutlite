#include "SectionFill.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <unordered_map>

namespace {

struct Pt {
    double u, v;
};
struct Seg {
    Pt a, b;
};
struct IPt {
    int64_t u, v;
    bool operator==(const IPt& o) const { return u == o.u && v == o.v; }
};
struct ISeg {
    IPt a, b;
};
struct IPtHash {
    size_t operator()(const IPt& p) const {
        return std::hash<uint64_t>()(uint64_t(p.u) * 0x9E3779B97F4A7C15ull ^ uint64_t(p.v) * 0xC2B2AE3D27D4EB4Full);
    }
};

// The point where the edge p-q crosses the plane. The two triangles that share an edge must get exactly the same point, so
// the ends are always taken in the same order.
Pt crossing(const float* p, const float* q, int axis, double position) {
    if (std::lexicographical_compare(q, q + 3, p, p + 3)) std::swap(p, q);
    const int u = (axis + 1) % 3, v = (axis + 2) % 3;
    const double t = (position - double(p[axis])) / (double(q[axis]) - double(p[axis]));
    return {p[u] + t * (double(q[u]) - p[u]), p[v] + t * (double(q[v]) - p[v])};
}

std::vector<Seg> cutSegments(const Model& model, const std::vector<PartRange>& ranges, int axis, float position, bool flip) {
    std::vector<Seg> segs;
    for (const PartRange& r : ranges) {
        if (r.batch < 0 || size_t(r.batch) >= model.batches.size()) continue;
        const MeshBatch& b = model.batches[size_t(r.batch)];
        const size_t end = std::min(size_t(r.start) + r.count, b.indices.size());
        const float* vert = b.vertices.data();
        auto kept = [&](const float* p) { return flip ? p[axis] >= position : p[axis] <= position; };
        for (size_t i = r.start; i + 2 < end; i += 3) {
            const float* p[3] = {vert + size_t(b.indices[i]) * 6, vert + size_t(b.indices[i + 1]) * 6,
                                 vert + size_t(b.indices[i + 2]) * 6};
            const bool k[3] = {kept(p[0]), kept(p[1]), kept(p[2])};
            if (k[0] == k[1] && k[1] == k[2]) continue;
            const int single = k[0] == k[1] ? 2 : (k[0] == k[2] ? 1 : 0);  // the corner alone on its side
            segs.push_back({crossing(p[single], p[(single + 1) % 3], axis, position),
                            crossing(p[single], p[(single + 2) % 3], axis, position)});
        }
    }
    return segs;
}

// Closes small gaps in the outline and drops what is still open, so that every line across the outline meets an even number
// of pieces.
void closeOutline(std::vector<ISeg>& segs, double maxGap) {
    std::unordered_map<IPt, int, IPtHash> degree;
    degree.reserve(segs.size() * 2);
    for (const ISeg& s : segs) {
        ++degree[s.a];
        ++degree[s.b];
    }
    std::vector<IPt> loose;
    for (const auto& [p, n] : degree)
        if (n % 2) loose.push_back(p);
    if (loose.empty()) return;
    std::sort(loose.begin(), loose.end(), [](const IPt& a, const IPt& b) { return a.v != b.v ? a.v < b.v : a.u < b.u; });
    if (loose.size() <= 20000) {
        struct Gap {
            double d;
            size_t i, j;
        };
        std::vector<Gap> gaps;
        for (size_t i = 0; i < loose.size(); ++i)
            for (size_t j = i + 1; j < loose.size() && double(loose[j].v - loose[i].v) <= maxGap && gaps.size() < 2000000; ++j) {
                const double d = std::hypot(double(loose[j].u - loose[i].u), double(loose[j].v - loose[i].v));
                if (d <= maxGap) gaps.push_back({d, i, j});
            }
        std::sort(gaps.begin(), gaps.end(), [](const Gap& a, const Gap& b) { return a.d < b.d; });
        std::vector<char> used(loose.size(), 0);
        for (const Gap& g : gaps) {
            if (used[g.i] || used[g.j]) continue;
            used[g.i] = used[g.j] = 1;
            segs.push_back({loose[g.i], loose[g.j]});
        }
    }
    // Pieces that hang loose at one end go, one after the other, until only closed outlines are left.
    std::unordered_map<IPt, std::vector<uint32_t>, IPtHash> at;
    at.reserve(segs.size() * 2);
    for (size_t i = 0; i < segs.size(); ++i) {
        at[segs[i].a].push_back(uint32_t(i));
        at[segs[i].b].push_back(uint32_t(i));
    }
    std::vector<char> gone(segs.size(), 0);
    std::unordered_map<IPt, int, IPtHash> left;
    left.reserve(at.size());
    std::vector<IPt> ends;
    for (const auto& [p, list] : at) {
        left[p] = int(list.size());
        if (list.size() == 1) ends.push_back(p);
    }
    while (!ends.empty()) {
        const IPt p = ends.back();
        ends.pop_back();
        if (left[p] != 1) continue;
        for (uint32_t i : at[p]) {
            if (gone[i]) continue;
            gone[i] = 1;
            --left[p];
            const IPt other = segs[i].a == p ? segs[i].b : segs[i].a;
            if (--left[other] == 1) ends.push_back(other);
            break;
        }
    }
    size_t n = 0;
    for (size_t i = 0; i < segs.size(); ++i)
        if (!gone[i]) segs[n++] = segs[i];
    segs.resize(n);
}

}  // namespace

SectionFill sectionFill(const Model& model, const std::vector<PartRange>& ranges, int axis, float position, bool flip) {
    SectionFill out;
    const std::vector<Seg> raw = cutSegments(model, ranges, axis, position, flip);
    if (raw.size() < 3) return out;
    constexpr double kInf = std::numeric_limits<double>::infinity();
    double lo[2] = {kInf, kInf}, hi[2] = {-kInf, -kInf};
    for (const Seg& s : raw)
        for (const Pt& p : {s.a, s.b}) {
            lo[0] = std::min(lo[0], p.u);
            hi[0] = std::max(hi[0], p.u);
            lo[1] = std::min(lo[1], p.v);
            hi[1] = std::max(hi[1], p.v);
        }
    const double extent = std::max(hi[0] - lo[0], hi[1] - lo[1]);
    if (!(extent > 0.0) || !std::isfinite(extent)) return out;

    // The outline on a fine grid (a millionth of its size), so that points that belong together are equal.
    double cells = 1048576.0;
    std::vector<ISeg> outline;
    outline.reserve(raw.size());
    auto snap = [&](const Pt& p) {
        return IPt{int64_t(std::llround((p.u - lo[0]) / extent * cells)), int64_t(std::llround((p.v - lo[1]) / extent * cells))};
    };
    for (const Seg& s : raw) {
        const ISeg t{snap(s.a), snap(s.b)};
        if (!(t.a == t.b)) outline.push_back(t);
    }
    closeOutline(outline, cells * 0.02);

    // Sweep along v: between two neighbouring point heights the outline pieces do not start or end, and the inside lies
    // between the 1st and 2nd, 3rd and 4th, ... piece. A pair that stays the same over several heights gives one trapezoid.
    struct Side {
        double u0, v0, u1, v1;  // v0 < v1
        int partner = -1, next = -1;
        double from = 0.0;
        double at(double v) const { return u0 + (u1 - u0) * (v - v0) / (v1 - v0); }
    };
    std::vector<Side> sides;
    std::vector<int64_t> heights;
    for (;;) {
        sides.clear();
        heights.clear();
        for (const ISeg& s : outline) {
            if (s.a.v == s.b.v) continue;
            const IPt &p = s.a.v < s.b.v ? s.a : s.b, &q = s.a.v < s.b.v ? s.b : s.a;
            sides.push_back({double(p.u), double(p.v), double(q.u), double(q.v)});
            heights.push_back(p.v);
            heights.push_back(q.v);
        }
        std::sort(heights.begin(), heights.end());
        heights.erase(std::unique(heights.begin(), heights.end()), heights.end());
        double work = 0.0;
        for (const Side& s : sides)
            work += double(std::lower_bound(heights.begin(), heights.end(), int64_t(s.v1)) -
                           std::lower_bound(heights.begin(), heights.end(), int64_t(s.v0)));
        if (work < 3e7 || cells < 2048.0) break;
        // Extremely detailed outline: a coarser grid keeps it quick (equal points stay equal, so it stays closed).
        cells /= 4.0;
        for (ISeg& s : outline)
            for (IPt* p : {&s.a, &s.b}) *p = {(p->u + 2) / 4, (p->v + 2) / 4};
    }
    if (sides.empty()) return out;
    std::sort(sides.begin(), sides.end(), [](const Side& a, const Side& b) { return a.v0 < b.v0; });

    const int ua = (axis + 1) % 3, va = (axis + 2) % 3;
    const double scale = extent / cells;
    auto emitPiece = [&](const Side& l, const Side& r, double v0, double v1) {
        const double lu0 = l.at(v0), ru0 = std::max(lu0, r.at(v0)), lu1 = l.at(v1), ru1 = std::max(lu1, r.at(v1));
        auto point = [&](double u, double v, float widen) {
            float p[6] = {0.f, 0.f, 0.f, 0.f, 0.f, 0.f};
            p[axis] = position;
            p[ua] = float(lo[0] + u * scale);
            p[va] = float(lo[1] + v * scale);
            p[3 + va] = widen;
            out.vertices.insert(out.vertices.end(), p, p + 6);
        };
        point(lu0, v0, -1.f);
        point(ru0, v0, -1.f);
        point(ru1, v1, 1.f);
        point(lu0, v0, -1.f);
        point(ru1, v1, 1.f);
        point(lu1, v1, 1.f);
    };
    std::vector<int> active, open;  // active: pieces crossing this strip, in order of u; open: left sides of running trapezoids
    std::vector<double> key(sides.size(), 0.0);
    size_t nextSide = 0;
    for (size_t h = 0; h + 1 < heights.size(); ++h) {
        const double y0 = double(heights[h]), mid = 0.5 * (y0 + double(heights[h + 1]));
        active.erase(std::remove_if(active.begin(), active.end(), [&](int i) { return sides[size_t(i)].v1 <= y0; }), active.end());
        while (nextSide < sides.size() && sides[nextSide].v0 <= y0) active.push_back(int(nextSide++));
        for (int i : active) key[size_t(i)] = sides[size_t(i)].at(mid);
        for (size_t i = 1; i < active.size(); ++i) {  // almost in order already
            const int s = active[i];
            size_t j = i;
            for (; j > 0 && key[size_t(active[j - 1])] > key[size_t(s)]; --j) active[j] = active[j - 1];
            active[j] = s;
        }
        for (size_t i = 0; i + 1 < active.size(); i += 2) sides[size_t(active[i])].next = active[i + 1];
        for (int l : open) {
            Side& s = sides[size_t(l)];
            if (s.next == s.partner) continue;
            emitPiece(s, sides[size_t(s.partner)], s.from, y0);
            s.partner = -1;
        }
        open.clear();
        for (size_t i = 0; i + 1 < active.size(); i += 2) {
            Side& s = sides[size_t(active[i])];
            if (s.partner != s.next) {
                s.partner = s.next;
                s.from = y0;
            }
            open.push_back(active[i]);
        }
        for (int l : open) sides[size_t(l)].next = -1;
    }
    for (int l : open) {
        const Side& s = sides[size_t(l)];
        emitPiece(s, sides[size_t(s.partner)], s.from, double(heights.back()));
    }
    return out;
}
