#include "EdgeFacing.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <numeric>
#include <thread>
#include <unordered_map>

namespace {

struct Point {
    float x, y, z;
    bool operator==(const Point& o) const { return x == o.x && y == o.y && z == o.z; }
};
struct PointHash {
    size_t operator()(const Point& p) const {
        uint32_t b[3];
        const float f[3] = {p.x + 0.f, p.y + 0.f, p.z + 0.f};  // -0 and 0 are the same place
        std::memcpy(b, f, sizeof b);
        uint64_t h = b[0] * 0x9E3779B97F4A7C15ull;
        h = (h ^ (h >> 29) ^ b[1]) * 0xBF58476D1CE4E5B9ull;
        h = (h ^ (h >> 31) ^ b[2]) * 0x94D049BB133111EBull;
        return size_t(h ^ (h >> 30));
    }
};
struct Vec {
    double x = 0, y = 0, z = 0;
};
Vec sub(const Point& a, const Point& b) { return {double(a.x) - b.x, double(a.y) - b.y, double(a.z) - b.z}; }
Vec cross(const Vec& a, const Vec& b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
double dot(const Vec& a, const Vec& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

uint64_t pairKey(uint32_t a, uint32_t b) { return uint64_t(std::min(a, b)) << 32 | std::max(a, b); }
uint64_t mix(uint64_t h) {
    h = (h ^ (h >> 30)) * 0xBF58476D1CE4E5B9ull;
    h = (h ^ (h >> 27)) * 0x94D049BB133111EBull;
    return h ^ (h >> 31);
}

void facePart(const Model& model, const Part& part, std::vector<int8_t>& facing) {
    // The part's triangles, with corners at the same place made one point.
    std::unordered_map<Point, uint32_t, PointHash> ids;
    std::vector<Point> points;
    std::vector<uint32_t> tris;
    size_t total = 0;
    for (const PartRange& r : part.ranges) total += r.count;
    tris.reserve(total);
    ids.reserve(total / 5);
    for (const PartRange& r : part.ranges) {
        if (r.batch < 0 || size_t(r.batch) >= model.batches.size() || r.count < 3) continue;
        const MeshBatch& b = model.batches[size_t(r.batch)];
        const uint32_t* index = b.indices.data() + r.start;
        const auto [lo, hi] = std::minmax_element(index, index + r.count);
        const uint32_t first = *lo;
        std::vector<uint32_t> known(size_t(*hi - first) + 1, UINT32_MAX);
        for (uint32_t i = 0; i + 2 < r.count; i += 3) {
            uint32_t t[3];
            for (uint32_t k = 0; k < 3; ++k) {
                uint32_t& id = known[index[i + k] - first];
                if (id == UINT32_MAX) {
                    const float* v = b.vertices.data() + size_t(index[i + k]) * 6;
                    const Point p{v[0], v[1], v[2]};
                    const auto [it, added] = ids.try_emplace(p, uint32_t(points.size()));
                    if (added) points.push_back(p);
                    id = it->second;
                }
                t[k] = id;
            }
            if (t[0] != t[1] && t[1] != t[2] && t[2] != t[0]) tris.insert(tris.end(), t, t + 3);
        }
    }

    // Connected pieces of the surface. One is a closed solid when each of its triangle sides is met by another triangle
    // running the opposite way (the sum of all sides, counted with their direction, is then zero), and it encloses a
    // positive volume (its triangles face outwards).
    std::vector<uint32_t> parent(points.size());
    std::iota(parent.begin(), parent.end(), 0u);
    auto root = [&](uint32_t p) {
        while (parent[p] != p) p = parent[p] = parent[parent[p]];
        return p;
    };
    for (size_t i = 0; i < tris.size(); i += 3) {
        const uint32_t a = root(tris[i]);
        parent[root(tris[i + 1])] = a;
        parent[root(tris[i + 2])] = a;
    }
    std::vector<uint64_t> balance(points.size(), 0);
    std::vector<double> volume(points.size(), 0.0);
    for (size_t i = 0; i < tris.size(); i += 3) {
        const uint32_t* t = &tris[i];
        const uint32_t c = root(t[0]);
        for (int k = 0; k < 3; ++k) {
            const uint32_t a = t[k], b = t[(k + 1) % 3];
            const uint64_t side = mix(pairKey(a, b) + 0x9E3779B97F4A7C15ull);
            balance[c] += a < b ? side : 0 - side;
        }
        const Point& o = points[c];
        volume[c] += dot(sub(points[t[0]], o), cross(sub(points[t[1]], o), sub(points[t[2]], o)));
    }

    // The part's edge lines, and the triangles on either side of each.
    struct Line {
        Vec n[2];
        int count = 0;
        bool exact = true;
    };
    std::unordered_map<uint64_t, Line> lines;
    std::vector<char> onLine(points.size(), 0);
    std::vector<uint64_t> keys(part.edgeCount / 2, 0);
    lines.reserve(keys.size() * 2);
    for (size_t i = 0; i < keys.size(); ++i) {
        const float* e = model.edges.data() + (size_t(part.edgeFirst) + i * 2) * 3;
        const auto a = ids.find({e[0], e[1], e[2]}), b = ids.find({e[3], e[4], e[5]});
        if (a == ids.end() || b == ids.end() || a->second == b->second) continue;
        const uint32_t c = root(a->second);
        if (balance[c] != 0 || !(volume[c] > 0.0)) continue;
        onLine[a->second] = onLine[b->second] = 1;
        keys[i] = pairKey(a->second, b->second);
        lines[keys[i]];
    }
    if (lines.empty()) return;
    for (size_t i = 0; i < tris.size(); i += 3) {
        const uint32_t* t = &tris[i];
        if (onLine[t[0]] + onLine[t[1]] + onLine[t[2]] < 2) continue;
        for (int k = 0; k < 3; ++k) {
            const uint32_t a = t[k], b = t[(k + 1) % 3];
            if (!onLine[a] || !onLine[b]) continue;
            const auto it = lines.find(pairKey(a, b));
            if (it == lines.end()) continue;
            Line& l = it->second;
            if (l.count < 2) {
                const Point &p = points[t[0]], &q = points[t[1]], &r = points[t[2]];
                const Vec u = sub(q, p), v = sub(r, p), w = sub(r, q), n = cross(u, v);
                const double len = std::sqrt(dot(n, n));
                // A sliver so thin that rounding decides which way it faces says nothing.
                const double longest = std::sqrt(std::max({dot(u, u), dot(v, v), dot(w, w)}));
                const double size = std::max({std::abs(p.x), std::abs(p.y), std::abs(p.z)}) + longest;
                if (len <= longest * size * 1e-5) l.exact = false;
                else l.n[l.count] = {n.x / len, n.y / len, n.z / len};
            }
            ++l.count;
        }
    }
    for (size_t i = 0; i < keys.size(); ++i) {
        if (keys[i] == 0) continue;
        const Line& l = lines[keys[i]];
        if (l.count != 2 || !l.exact) continue;
        int8_t f[8];
        for (int k = 0; k < 2; ++k) {
            f[k * 4] = int8_t(std::lround(l.n[k].x * 127));
            f[k * 4 + 1] = int8_t(std::lround(l.n[k].y * 127));
            f[k * 4 + 2] = int8_t(std::lround(l.n[k].z * 127));
            f[k * 4 + 3] = 0;
        }
        int8_t* out = facing.data() + (size_t(part.edgeFirst) + i * 2) * 8;
        std::copy(f, f + 8, out);
        std::copy(f, f + 8, out + 8);
    }
}

}  // namespace

void computeEdgeFacing(Model& model) {
    model.edgeFacing.clear();
    if (model.edges.empty() || model.triangleCount == 0) return;
    std::vector<int8_t> facing(model.edges.size() / 3 * 8, 0);
    std::vector<const Part*> parts;  // biggest first, so that the threads finish together
    for (const Part& p : model.parts)
        if (p.edgeCount > 1 && !p.ranges.empty() && uint64_t(p.edgeFirst) + p.edgeCount <= model.edges.size() / 3) parts.push_back(&p);
    auto size = [](const Part* p) {
        size_t n = 0;
        for (const PartRange& r : p->ranges) n += r.count;
        return n;
    };
    std::stable_sort(parts.begin(), parts.end(), [&](const Part* a, const Part* b) { return size(a) > size(b); });
    std::atomic<size_t> next{0};
    auto work = [&] {
        for (size_t i; (i = next++) < parts.size();) facePart(model, *parts[i], facing);
    };
    std::vector<std::thread> threads;
    if (model.triangleCount > 50000)
        for (size_t t = 1; t < std::min({parts.size(), size_t(std::thread::hardware_concurrency()), size_t(8)}); ++t)
            threads.emplace_back(work);
    work();
    for (std::thread& t : threads) t.join();
    if (std::any_of(facing.begin(), facing.end(), [](int8_t v) { return v != 0; })) model.edgeFacing = std::move(facing);
}
