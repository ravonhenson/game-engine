#include "engine/probe_volume.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <stdexcept>

namespace engine {
// std430 layout in shaders/probes.glsl.
static_assert(sizeof(ProbeLight) == 48 && offsetof(ProbeLight, bounce) == 16 &&
              offsetof(ProbeLight, emitters) == 32 && offsetof(ProbeLight, sky_occlusion) == 44);
static_assert(sizeof(ProbeDistance) == 8 && offsetof(Probe, distance) == 1728 &&
              offsetof(Probe, placement) == 2880 && offsetof(Probe, samples) == 2896 &&
              sizeof(Probe) == 2912);
static_assert(sizeof(ProbePlacement) == 16 && offsetof(ProbePlacement, state) == 12);

namespace {
bool finite(Vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
bool radiance(Vec3 v) {
    return finite(v) && v.x >= 0 && v.y >= 0 && v.z >= 0;
}
Vec3 normalized(Vec3 v) {
    const float l2 = dot(v, v);
    return l2 > 1.e-20f && std::isfinite(l2) ? v * (1 / std::sqrt(l2)) : Vec3{};
}
float fold(float a, float b) {
    return std::copysign(1 - std::abs(b), a < 0 ? -1.f : 1.f);
}

struct Filter {
    std::array<uint32_t, 4> indices;
    std::array<float, 4> weights;
};
// Reflect over each octahedral seam, including the shared south pole.
Filter filter(Vec3 d, int side) {
    const float inv = 1 / (std::abs(d.x) + std::abs(d.y) + std::abs(d.z));
    float u = d.x * inv, v = d.y * inv;
    if (d.z < 0) {
        const float x = fold(u, v);
        v             = fold(v, u);
        u             = x;
    }
    u           = (u * .5f + .5f) * side - .5f;
    v           = (v * .5f + .5f) * side - .5f;
    const int x = int(std::floor(u)), y = int(std::floor(v));
    const float a = u - x, b = v - y;
    auto index = [side](int i, int j) {
        if (i < 0 || i >= side) {
            i = std::clamp(i, 0, side - 1);
            j = side - 1 - j;
        }
        if (j < 0 || j >= side) {
            j = std::clamp(j, 0, side - 1);
            i = side - 1 - i;
        }
        return uint32_t(i + j * side);
    };
    return {{index(x, y), index(x + 1, y), index(x, y + 1), index(x + 1, y + 1)},
            {(1 - a) * (1 - b), a * (1 - b), (1 - a) * b, a * b}};
}
float visibility(const Probe& probe, Vec3 delta, float distance) {
    if (distance <= 1.e-10f) return 1;
    const auto f = filter(delta, Probe::distance_side);
    float mean = 0, square = 0;
    for (unsigned k = 0; k < 4; ++k) {
        const auto m = probe.distance[f.indices[k]];
        mean += f.weights[k] * m.mean;
        square += f.weights[k] * m.square;
    }
    if (distance <= mean) return 1;
    const float variance = std::max(0.f, square - mean * mean);
    const float gap      = distance - mean;
    const float p        = variance / (variance + gap * gap);
    // Suppress the long tail of the one-sided Chebyshev bound.
    return p * p * p;
}
}  // namespace

bool ProbePlacement::well_formed() const {
    if (state == ProbeState::valid || state == ProbeState::inactive) return offset == Vec3{};
    const float d2 = dot(offset, offset);
    return state == ProbeState::relocated && d2 > 0 && d2 <= max_offset * max_offset;
}

namespace {
double anchor(uint32_t n) {
    return (n - 1u) / 2u;
}
double cell(float x, float step) {
    return std::round(double(x) / step);
}
float snapped(double index, float step) {
    return float(index * step);
}
}  // namespace

ProbeGrid ProbeGrid::around(Vec3 focus, float spacing, std::array<uint32_t, 3> counts,
                            uint32_t levels) {
    ProbeGrid result{{}, spacing, counts, levels};
    result.size();
    const auto first = [=](float x, uint32_t n) {
        return snapped(std::floor(double(x) / spacing) - anchor(n), spacing);
    };
    result.focus  = focus;
    result.origin = {first(focus.x, counts[0]), first(focus.y, counts[1]),
                     first(focus.z, counts[2])};
    result.size();
    return result;
}

ProbeGrid ProbeGrid::level(uint32_t index) const {
    if (index >= levels || index >= max_levels) throw std::out_of_range("invalid probe level");
    if (index == 0) return {origin, spacing, counts, 1, focus};
    const auto scale = 1u << index;
    const auto step  = spacing * scale;
    // Work in whole world cells. Floor (including for negative coordinates)
    // makes snapping independent of the direction the camera approached from.
    const auto first = [&](float x, uint32_t n) {
        const auto a = anchor(n);
        return snapped(std::floor((cell(x, spacing) + a) / scale) - a, step);
    };
    return {{first(origin.x, counts[0]), first(origin.y, counts[1]), first(origin.z, counts[2])},
            step,
            counts,
            1,
            focus};
}

Vec3 ProbeGrid::first_cell() const {
    return {float(cell(origin.x, spacing)), float(cell(origin.y, spacing)),
            float(cell(origin.z, spacing))};
}

Vec3 ProbeGrid::border_shift() const {
    if (!focus) return {};
    const auto shift = [this](float x) {
        const double coordinate = double(x) / spacing;
        const float t           = float(2 * (coordinate - std::floor(coordinate)) - 1);
        return t * std::abs(t) * (3 - 2 * std::abs(t));
    };
    return {shift(focus->x), shift(focus->y), shift(focus->z)};
}

uint32_t ProbeGrid::size() const {
    if (!levels || levels > max_levels || !finite(origin) || (focus && !finite(*focus)) ||
        !std::isfinite(spacing) || spacing < 1.e-8f ||
        spacing * (1u << (levels - 1)) > std::sqrt(std::numeric_limits<float>::max()) * .25f)
        throw std::invalid_argument("invalid probe grid origin, spacing or level count");
    uint32_t count = levels;
    for (auto n : counts) {
        if (n < 2 || n > UINT32_MAX / sizeof(Probe) / count)
            throw std::invalid_argument("invalid probe grid dimensions");
        count *= n;
    }
    if (focus) {
        // A caller can edit this public descriptor. Never combine the blend
        // center of one lattice with the sample positions of another.
        const auto valid = [&](float x, float first, uint32_t n) {
            return snapped(std::floor(double(x) / spacing) - anchor(n), spacing) == first;
        };
        if (!valid(focus->x, origin.x, counts[0]) || !valid(focus->y, origin.y, counts[1]) ||
            !valid(focus->z, origin.z, counts[2]))
            throw std::invalid_argument("probe grid and focus disagree");
    }
    for (uint32_t i = 0; i < levels; ++i) {
        const auto part  = level(i);
        const auto a     = part.origin;
        const auto end   = center((i + 1) * (count / levels) - 1);
        const auto valid = [&](float lo, float hi) {
            if (!std::isfinite(lo) || !std::isfinite(hi) || hi <= lo || lo + part.spacing == lo ||
                hi - part.spacing == hi)
                return false;
            if (!scrolling()) return true;
            // Refuse aliased lattice coordinates before allocating or dispatching.
            return std::max(std::abs(double(lo)), std::abs(double(hi))) <=
                       8388608. * part.spacing &&
                   snapped(cell(lo, part.spacing), part.spacing) == lo;
        };
        if (!valid(a.x, end.x) || !valid(a.y, end.y) || !valid(a.z, end.z))
            throw std::invalid_argument("unrepresentable or misaligned probe grid extent");
    }
    return count;
}

float ProbeGrid::spacing_at(uint32_t index) const {
    const auto per = cells_per_level();
    if (!per || index / per >= levels || index / per >= max_levels)
        throw std::out_of_range("invalid probe index");
    return spacing * (1u << (index / per));
}

Vec3 ProbeGrid::center(uint32_t index) const {
    const auto [x, y, z] = counts;
    if (!x || !y || !z) throw std::out_of_range("invalid probe index");
    const auto part = level(index / x / y / z);
    const Vec3 offset{float(index % x), float(index / x % y), float(index / x / y % z)};
    // Round once at the absolute lattice index. Adding to a previously
    // rounded origin can move a retained center by one world-space ULP.
    if (scrolling()) return (part.first_cell() + offset) * part.spacing;
    return part.origin + offset * part.spacing;
}

ProbeOverlap ProbeOverlap::between(const ProbeGrid& current, const ProbeGrid& previous) {
    ProbeOverlap result;
    current.size();
    previous.size();
    if (current.counts != previous.counts) return result;
    // Preserve strict replacement semantics for ordinary hand-placed grids.
    if ((!current.scrolling() || !previous.scrolling()) && current != previous) return result;
    const auto per = current.cells_per_level();
    for (uint32_t i = 0; i < current.levels; ++i) {
        const auto now = current.level(i);
        for (uint32_t j = 0; j < previous.levels; ++j) {
            const auto old = previous.level(j);
            if (now.spacing != old.spacing) continue;
            const auto shift = [&](float a, float b) {
                return int32_t(cell(a, now.spacing) - cell(b, old.spacing));
            };
            const auto a = now.origin, b = old.origin;
            const std::array delta{shift(a.x, b.x), shift(a.y, b.y), shift(a.z, b.z)};
            uint32_t overlap = 1;
            for (size_t axis = 0; axis < 3; ++axis)
                overlap *=
                    uint32_t(std::max(0, int32_t(current.counts[axis]) - std::abs(delta[axis])));
            if (overlap) {
                result.shifts[i] = {delta, int32_t(per * j)};
                result.retained += overlap;
            }
            break;
        }
    }
    return result;
}

uint32_t ProbeOverlap::previous_index(const ProbeGrid& current, uint32_t index) const {
    const auto per = current.cells_per_level();
    if (!per || index / per >= current.levels || index / per >= shifts.size()) return UINT32_MAX;
    const auto& shift = shifts[index / per];
    if (shift.base < 0) return UINT32_MAX;
    uint32_t stride = 1, prior = uint32_t(shift.base);
    for (uint32_t i = 0; i < 3; ++i) {
        const auto n     = current.counts[i];
        const auto coord = uint32_t(int32_t(index % n) + shift.delta[i]);
        if (coord >= n) return UINT32_MAX;
        prior += coord * stride;
        stride *= n;
        index /= n;
    }
    return prior;
}

namespace {
using Kind           = ProbeChange::Kind;
constexpr float full = ProbeHistoryLength::limit;

// Scale the incoming observation's weight. A cap of N prior samples retains
// N/(N+1) of history. Do not arm recovery for a cut smaller than the ordinary 3%.
float capFor(float strength, float minimum) {
    if (!strength || strength * full <= minimum + 1) return full;
    return (minimum + 1) / strength - 1;
}
ProbeHistoryLength changeLimit(Kind kind, float strength) {
    if (!(strength >= 0 && strength <= 1))
        throw std::invalid_argument("invalid probe change strength");
    switch (kind) {
        case Kind::direct_light: return {capFor(strength, 0)};
        case Kind::moving_light: return {capFor(strength, 2)};
        case Kind::moving_geometry:
            return {capFor(strength, 2), capFor(strength, 1), 0, capFor(strength, 1)};
        case Kind::shading: return {capFor(strength, 1), full, 0, capFor(strength, 0)};
        case Kind::lighting: return {capFor(strength, 0), full, 0, capFor(strength, 0)};
        case Kind::geometry: {
            const float cap = capFor(strength, 0);
            return {cap, cap, 0, cap};
        }
    }
    throw std::invalid_argument("invalid probe change kind");
}
void restrictHistory(ProbeHistoryLength& out, float light, float distance, float sources) {
    out.light    = std::min(out.light, light);
    out.distance = std::min(out.distance, distance);
    out.sources  = std::min(out.sources, sources);
}
}  // namespace

void ProbeChanges::everywhere(Kind kind, float strength) {
    const auto cap = changeLimit(kind, strength);
    adaptive       = true;
    restrictHistory(global_, cap.light, cap.distance,
                    kind == Kind::moving_light ? cap.light : cap.sources);
}
void ProbeChanges::illumination(Kind kind, float strength, float travel) {
    if ((kind != Kind::moving_light && kind != Kind::lighting) || !std::isfinite(travel) ||
        travel < 0)
        throw std::invalid_argument("invalid probe illumination change");
    const auto cap = changeLimit(kind, strength);
    adaptive       = true;
    global_.light  = std::min(global_.light, cap.light);
    travel_        = std::max(travel_, travel);
}
void ProbeChanges::include(const ProbeChange& change) {
    const auto [lo, hi, kind, strength, travel] = change;
    if (!finite(lo) || !finite(hi) || lo.x > hi.x || lo.y > hi.y || lo.z > hi.z ||
        !std::isfinite(travel) || travel < 0 ||
        (travel && kind != Kind::moving_light && kind != Kind::moving_geometry))
        throw std::invalid_argument("invalid probe change region");
    const auto cap = changeLimit(kind, strength);
    adaptive       = true;
    if (!travel && cap.light >= global_.light && cap.distance >= global_.distance &&
        cap.sources >= global_.sources)
        return;
    const float geometry = kind == Kind::moving_geometry ? travel : 0;
    const auto size      = hi + lo * -1.f;
    // Keep the largest individual blocker, not the size of a merged crowd.
    const float span = geometry > 0 ? std::max({size.x, size.y, size.z}) : 0;
    const float lamp = kind == Kind::moving_light ? travel : 0;
    // Bound per-probe work even on a streaming burst. Fold overflow into the
    // nearest existing box, conservatively retaining both extents and effects.
    if (count_ < capacity) {
        regions_[count_++] = {lo, cap.light, hi, cap.distance, cap.sources, lamp, geometry, span};
        return;
    }
    size_t best   = 0;
    float nearest = std::numeric_limits<float>::infinity();
    for (size_t i = 0; i < count_; ++i) {
        const auto& r    = regions_[i];
        const auto delta = (lo + hi) + (r.low + r.high) * -1.f;
        const auto score = dot(delta, delta);
        if (score < nearest) {
            best    = i;
            nearest = score;
        }
    }
    auto& r    = regions_[best];
    r.low      = {std::min(lo.x, r.low.x), std::min(lo.y, r.low.y), std::min(lo.z, r.low.z)};
    r.high     = {std::max(hi.x, r.high.x), std::max(hi.y, r.high.y), std::max(hi.z, r.high.z)};
    r.light    = std::min(r.light, cap.light);
    r.distance = std::min(r.distance, cap.distance);
    r.sources  = std::min(r.sources, cap.sources);
    r.travel   = std::max(r.travel, lamp);
    r.span     = std::max(r.span, span);
    r.geometry = std::max(r.geometry, geometry);
}
ProbeHistoryLength ProbeChanges::limits(Vec3 center, float spacing) const {
    if (!adaptive) return {};
    auto cap     = global_;
    float travel = travel_, geometry = 0;
    const float pad = 2 * spacing;
    for (const auto& r : regions()) {
        const Vec3 gap{std::max({r.low.x - center.x, center.x - r.high.x, 0.f}),
                       std::max({r.low.y - center.y, center.y - r.high.y, 0.f}),
                       std::max({r.low.z - center.z, center.z - r.high.z, 0.f})};
        if (std::max({gap.x, gap.y, gap.z}) <= pad) {
            restrictHistory(cap, r.light, r.distance, r.sources);
            // Approximate the fraction of the probe's field swept by a
            // blocker as angular width times angular travel. Clamp the
            // near field at one cell. Keep depth response independent.
            const float range = std::max({spacing, gap.x, gap.y, gap.z});
            const float width = r.span > 0 ? std::min(1.f, r.span / range) : 1.f;
            travel   = std::max({travel, r.travel, r.geometry * width * (spacing / range)});
            geometry = std::max(geometry, r.geometry);
        } else if (r.light <= 1) {
            // Large emitters and blockers can change the first visible
            // source up to an extra diagonal away. Keep distance intact.
            const auto span   = r.high + r.low * -1.f;
            const float reach = pad + std::sqrt(dot(span, span));
            if (dot(gap, gap) <= reach * reach) restrictHistory(cap, 1, full, r.sources);
        }
    }
    // Limit the distance travelled during accumulation separately per level.
    if (travel > 0)
        cap.light =
            std::min(cap.light, capFor(std::min(1.f, 3 * travel / (light_cells * spacing)), 2));
    if (geometry > 0) {
        const auto limit = capFor(std::min(1.f, 2 * geometry / (distance_cells * spacing)), 1);
        restrictHistory(cap, full, limit, limit);
    }
    return cap;
}

ProbeVolume::ProbeVolume(ProbeGrid grid, std::vector<Probe> data)
    : grid_(grid), data_(std::move(data)) {
    if (grid_.size() != data_.size())
        throw std::invalid_argument("probe count does not match grid");
    for (const auto& p : data_) {
        const auto length = [](float x) { return x >= 1 && x <= ProbeHistoryLength::limit; };
        if (!length(p.samples.light) || !length(p.samples.distance) || !length(p.samples.sources) ||
            !(p.samples.recovery >= 0 &&
              p.samples.recovery <= ProbeHistoryLength::recovery_frames) ||
            p.samples.recovery != std::floor(p.samples.recovery))
            throw std::invalid_argument("invalid probe history length");
        if (!p.placement.well_formed()) throw std::invalid_argument("Invalid probe placement");
        switch (p.placement.state) {
            case ProbeState::valid: ++counts_.valid; break;
            case ProbeState::relocated: ++counts_.relocated; break;
            case ProbeState::inactive: ++counts_.inactive; break;
        }
        for (const auto& c : p.light) {
            if (!radiance(c.sky) || !radiance(c.bounce) || !radiance(c.emitters))
                throw std::invalid_argument("invalid probe radiance");
            if (!(c.sky_occlusion >= 0 && c.sky_occlusion <= 1))
                throw std::invalid_argument("invalid probe sky occlusion");
        }
        for (auto m : p.distance)
            if (!std::isfinite(m.mean) || !std::isfinite(m.square) || m.mean < 0 || m.square < 0 ||
                m.square < m.mean * m.mean * (1 - 1.e-5f))
                throw std::invalid_argument("invalid probe distance moments");
    }
}

Vec3 ProbeVolume::direction(uint32_t texel, uint32_t side) {
    if (!side || texel / side >= side) throw std::out_of_range("invalid probe texel");
    float x       = 2 * (float(texel % side) + .5f) / side - 1;
    float y       = 2 * (float(texel / side) + .5f) / side - 1;
    const float z = 1 - std::abs(x) - std::abs(y);
    return normalized(z < 0 ? Vec3{fold(x, y), fold(y, x), z} : Vec3{x, y, z});
}

namespace {
ProbeLookup sampleLevel(std::span<const Probe> data, const ProbeGrid& grid, uint32_t level,
                        float spacing, Vec3 p, Vec3 n, Vec3 ng, Vec3 border,
                        std::span<const ProbePlacement> current, const ProbeReprojection* remap) {
    ProbeLookup result;
    const auto [nx, ny, nz] = grid.counts;
    const Vec3 q            = p + ng * .12f;
    const auto base         = [](float t, uint32_t count) {
        return uint32_t(std::clamp(t, 0.f, float(count - 2)));
    };
    // Ease the trilinear stencil away from a departing column. Exactly
    // at a scroll both grids then use only their shared centers. Visibility
    // and facing still use the true receiver position.
    const auto stencil = [](float q, float shift, uint32_t n) {
        return std::clamp(q, std::max(0.f, shift), float(n - 1) + std::min(0.f, shift));
    };
    const Vec3 cursor{stencil(q.x, border.x, nx), stencil(q.y, border.y, ny),
                      stencil(q.z, border.z, nz)};
    const auto x = base(cursor.x, nx), y = base(cursor.y, ny), z = base(cursor.z, nz);
    const float a = std::clamp(cursor.x - x, 0.f, 1.f), b = std::clamp(cursor.y - y, 0.f, 1.f),
                c = std::clamp(cursor.z - z, 0.f, 1.f);
    const auto f  = filter(n, Probe::light_side);
    for (unsigned i = 0; i < 8; ++i) {
        float w = (i & 1 ? a : 1 - a) * (i & 2 ? b : 1 - b) * (i & 4 ? c : 1 - c);
        if (w <= 0) continue;
        const auto u = x + (i & 1), v = y + ((i >> 1) & 1), t = z + (i >> 2);
        const auto index  = level * grid.cells_per_level() + u + nx * (v + ny * t);
        const auto source = remap ? remap->overlap.previous_index(grid, index) : index;
        if (source == UINT32_MAX) continue;
        const auto& probe = data[source];
        if (probe.placement.state == ProbeState::inactive ||
            (!current.empty() && current[index] != probe.placement))
            continue;
        const auto center = Vec3{float(u), float(v), float(t)} + probe.placement.offset;
        const Vec3 delta  = q + center * (-1);
        const float len   = std::sqrt(dot(delta, delta));
        const float vis   = visibility(probe, delta, len * spacing);
        // Discard weak evidence before renormalizing. Otherwise a single
        // barely visible corner can contribute its entire radiance across a wall.
        if (vis < .1f) continue;
        // Measure signed distance to the receiver plane in cell units. A
        // cosine to the biased point gives probes behind a flat surface more
        // influence near cell corners, imprinting the lattice on the wall.
        const float side  = dot(center + p * (-1), ng);
        const float front = std::clamp((side + .05f) / .3f, 0.f, 1.f);
        w *= vis * (.005f + .995f * front * front * (3 - 2 * front));
        for (unsigned k = 0; k < 4; ++k) {
            const auto& l         = probe.light[f.indices[k]];
            const float s         = w * f.weights[k];
            result.light.sky      = result.light.sky + l.sky * s;
            result.light.bounce   = result.light.bounce + l.bounce * s;
            result.light.emitters = result.light.emitters + l.emitters * s;
            result.light.sky_occlusion += l.sky_occlusion * s;
        }
        result.weight += w;
    }
    if (result.weight > 0) {
        const float inv = 1 / result.weight;
        result.light    = {result.light.sky * inv, result.light.bounce * inv,
                           result.light.emitters * inv,
                           std::clamp(result.light.sky_occlusion * inv, 0.f, 1.f)};
    } else
        result.light.sky_occlusion = 1;
    return result;
}
}  // namespace

ProbeLookup ProbeVolume::lookup(Vec3 position, Vec3 normal, Vec3 geometric_normal,
                                std::span<const ProbePlacement> current,
                                const ProbeReprojection* remap) const {
    return lookup_relative(position, {}, normal, geometric_normal, current, remap);
}

ProbeLookup ProbeVolume::lookup_relative(Vec3 origin, Vec3 delta, Vec3 normal,
                                         Vec3 geometric_normal,
                                         std::span<const ProbePlacement> current,
                                         const ProbeReprojection* remap) const {
    const auto& grid = remap ? remap->grid : grid_;
    if ((remap && remap->previous != grid_) ||
        (!current.empty() && current.size() != grid.cells_per_level() * grid.levels))
        throw std::invalid_argument("Mismatched probe reprojection or placements");
    ProbeLookup result;
    const auto [nx, ny, nz] = grid.counts;
    const Vec3 n = normalized(normal), ng = normalized(geometric_normal);
    if (n == Vec3{} || ng == Vec3{}) return result;
    const float width = std::min(
        2.f, grid.focus ? .5f * (std::min({nx, ny, nz}) / 2 - .5f) : .25f * std::min({nx, ny, nz}));
    const auto margin = [&](Vec3 v) {
        return std::min(
            {v.x + .5f, v.y + .5f, v.z + .5f, nx - .5f - v.x, ny - .5f - v.y, nz - .5f - v.z});
    };
    float remaining = 1;
    for (uint32_t i = 0; i < grid.levels && remaining > 0; ++i) {
        const auto part = grid.level(i);
        Vec3 local      = origin + part.origin * (-1);
        if (grid.scrolling()) {
            const auto base = part.first_cell();
            local           = {std::fma(-base.x, part.spacing, origin.x),
                               std::fma(-base.y, part.spacing, origin.y),
                               std::fma(-base.z, part.spacing, origin.z)};
        }
        const auto p = (local + delta) * (1 / part.spacing);
        if (!finite(p)) continue;
        float edge = margin(p);
        if (edge < 0) continue;
        if (remap) {
            const auto& s = remap->overlap.shifts[i];
            if (s.base < 0) continue;
            const auto& d = s.delta;
            edge          = std::min(edge, margin(p + Vec3{float(d[0]), float(d[1]), float(d[2])}));
            if (edge < 0) continue;
        }
        if (grid.focus && i + 1 < grid.levels) {
            const auto offset = (origin + *grid.focus * -1.f + delta) * (1 / part.spacing);
            edge              = std::min({edge, nx / 2 - .5f - std::abs(offset.x),
                                          ny / 2 - .5f - std::abs(offset.y), nz / 2 - .5f - std::abs(offset.z)});
            if (edge <= 0) continue;
        }
        result.covered = true;
        // Blend the independently normalized lookups. Blocked levels still
        // contribute black, so a wall cannot turn into a fallback to the sky.
        const float t     = i + 1 == grid.levels ? 1.f : std::min(edge / width, 1.f);
        const float share = remaining * t * t * (3 - 2 * t);
        if (share <= 0) continue;
        const auto l     = sampleLevel(data_, grid, i, part.spacing, p, n, ng, part.border_shift(),
                                       current, remap);
        result.light.sky = result.light.sky + l.light.sky * share;
        result.light.bounce   = result.light.bounce + l.light.bounce * share;
        result.light.emitters = result.light.emitters + l.light.emitters * share;
        result.light.sky_occlusion += l.light.sky_occlusion * share;
        result.weight += l.weight * share;
        remaining -= share;
    }
    return result;
}
}  // namespace engine
