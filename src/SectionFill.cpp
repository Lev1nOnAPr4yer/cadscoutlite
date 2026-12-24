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

// Makes the outline a set of closed curves, so that every line across it meets an even number of pieces: closes small gaps
// and drops what is still open. A gap is only closed where the outline clearly goes on behind it. Joining any two ends
// that are close compared with the part's size filled the space between the louvres of a car-sized floor (0.15.0).
class OutlineCloser {
public:
    OutlineCloser(std::vector<ISeg>& segs, double cells) : segs_(segs), cells_(cells) {}

    void run() {
        std::unordered_map<IPt, int, IPtHash> ids;
        ids.reserve(segs_.size() * 2);
        auto id = [&](const IPt& p) {
            const auto [it, added] = ids.try_emplace(p, int(points_.size()));
            if (added) points_.push_back(p);
            return it->second;
        };
        links_.reserve(segs_.size());
        for (const ISeg& s : segs_) {
            const int a = id(s.a), b = id(s.b);  // one after the other: the order of the points must not vary
            links_.push_back({a, b, false});
        }
        at_.resize(points_.size());
        for (size_t i = 0; i < links_.size(); ++i) {
            at_[size_t(links_[i].a)].push_back(int(i));
            at_[size_t(links_[i].b)].push_back(int(i));
        }
        if (openPoints(false).empty()) return;
        join(openPoints(false), cells_ * 0.0005, false);  // tiny gaps: always
        join(openPoints(true), cells_ * 0.02, true);      // e.g. a missing triangle: only straight on
        closeAlmostClosed();
        for (int p : openPoints(true)) dropFrom(p);
        dropInnerWalls();

        std::vector<ISeg> result;
        result.reserve(links_.size());
        for (const Link& l : links_)
            if (!l.gone) result.push_back({points_[size_t(l.a)], points_[size_t(l.b)]});
        segs_ = std::move(result);
    }

private:
    struct Link {
        int a, b;
        bool gone;
    };
    struct Chain {
        int end = -1;
        double length = 0.0;
        std::vector<int> links;
    };

    double distance(int a, int b) const {
        return std::hypot(double(points_[size_t(a)].u - points_[size_t(b)].u), double(points_[size_t(a)].v - points_[size_t(b)].v));
    }
    int other(int link, int p) const { return links_[size_t(link)].a == p ? links_[size_t(link)].b : links_[size_t(link)].a; }
    void remove(int link) {
        Link& l = links_[size_t(link)];
        l.gone = true;
        for (int p : {l.a, l.b}) {
            std::vector<int>& list = at_[size_t(p)];
            list.erase(std::find(list.begin(), list.end(), link));
        }
    }
    void add(int a, int b) {
        links_.push_back({a, b, false});
        at_[size_t(a)].push_back(int(links_.size()) - 1);
        at_[size_t(b)].push_back(int(links_.size()) - 1);
    }

    // Points where an odd number of pieces meet, or only the loose ends (one piece), sorted by height.
    std::vector<int> openPoints(bool endsOnly) const {
        std::vector<int> open;
        for (size_t p = 0; p < at_.size(); ++p)
            if (endsOnly ? at_[p].size() == 1 : at_[p].size() % 2 == 1) open.push_back(int(p));
        std::sort(open.begin(), open.end(), [&](int a, int b) {
            const IPt &p = points_[size_t(a)], &q = points_[size_t(b)];
            return p.v != q.v ? p.v < q.v : p.u < q.u;
        });
        return open;
    }

    // Follows the outline from a point along one of its pieces to the next junction or end.
    Chain follow(int from, int link) const {
        Chain c;
        int p = from;
        for (;;) {
            const int q = other(link, p);
            c.length += distance(p, q);
            c.links.push_back(link);
            c.end = p = q;
            const std::vector<int>& list = at_[size_t(p)];
            if (p == from || list.size() != 2) return c;
            link = list[0] == link ? list[1] : list[0];
        }
    }

    // Does the outline that ends at `end` point towards `to` (within 60 degrees)? Looks back about as far as the gap is wide.
    bool pointsTo(int end, int to) const {
        const double gap = distance(end, to);
        int p = end, link = at_[size_t(end)][0];
        for (int steps = 0; steps < 32; ++steps) {
            p = other(link, p);
            const std::vector<int>& list = at_[size_t(p)];
            if (distance(p, end) >= gap || list.size() != 2) break;
            link = list[0] == link ? list[1] : list[0];
        }
        const IPt &e = points_[size_t(end)], &back = points_[size_t(p)], &t = points_[size_t(to)];
        const double du = double(e.u - back.u), dv = double(e.v - back.v), gu = double(t.u - e.u), gv = double(t.v - e.v);
        return du * gu + dv * gv >= 0.5 * std::hypot(du, dv) * gap;
    }

    // Joins open points that are close together, nearest first.
    void join(const std::vector<int>& open, double maxGap, bool straightOn) {
        if (open.size() > 20000) return;
        struct Gap {
            double d;
            int a, b;
        };
        std::vector<Gap> gaps;
        for (size_t i = 0; i < open.size(); ++i)
            for (size_t j = i + 1; j < open.size() && gaps.size() < 2000000; ++j) {
                if (double(points_[size_t(open[j])].v - points_[size_t(open[i])].v) > maxGap) break;
                const double d = distance(open[i], open[j]);
                if (d <= maxGap) gaps.push_back({d, open[i], open[j]});
            }
        std::stable_sort(gaps.begin(), gaps.end(), [](const Gap& a, const Gap& b) { return a.d < b.d; });
        std::vector<char> used(points_.size(), 0);
        for (const Gap& g : gaps) {
            if (used[size_t(g.a)] || used[size_t(g.b)]) continue;
            if (straightOn && !(pointsTo(g.a, g.b) && pointsTo(g.b, g.a))) continue;
            used[size_t(g.a)] = used[size_t(g.b)] = 1;
            add(g.a, g.b);
        }
    }

    // An outline that is complete but for a gap of 1 % of its own length (a triangle missing at a corner).
    void closeAlmostClosed() {
        for (int p : openPoints(true)) {
            if (at_[size_t(p)].size() != 1) continue;  // closed from its other end already
            const Chain c = follow(p, at_[size_t(p)][0]);
            if (c.end != p && at_[size_t(c.end)].size() == 1 && distance(p, c.end) <= 0.01 * c.length) add(p, c.end);
        }
    }

    void dropFrom(int p) {
        while (at_[size_t(p)].size() == 1) {
            const int link = at_[size_t(p)][0], q = other(link, p);
            remove(link);
            p = q;
        }
    }

    // A sheet inside a closed outline that touches it at both ends: three pieces meet there. The shortest piece between two
    // such points goes, until an even number meets everywhere.
    void dropInnerWalls() {
        for (int round = 0; round < 1000; ++round) {
            const std::vector<int> open = openPoints(false);
            if (open.empty()) return;
            Chain best;
            bool bestOdd = false;
            for (int p : open)
                for (int link : at_[size_t(p)]) {
                    Chain c = follow(p, link);
                    if (c.end == p) continue;
                    const bool odd = at_[size_t(c.end)].size() % 2 == 1;
                    if (best.end < 0 || (odd && !bestOdd) || (odd == bestOdd && c.length < best.length)) {
                        best = std::move(c);
                        bestOdd = odd;
                    }
                }
            if (best.end < 0) return;
            for (int link : best.links) remove(link);
            for (int p : openPoints(true)) dropFrom(p);
        }
    }

    std::vector<ISeg>& segs_;
    const double cells_;
    std::vector<IPt> points_;
    std::vector<Link> links_;
    std::vector<std::vector<int>> at_;  // the pieces that meet at each point
};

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
    OutlineCloser(outline, cells).run();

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
