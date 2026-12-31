#include "engine/render_graph.h"

#include <algorithm>
#include <utility>

namespace engine::graph {
namespace {
using enum Access;

bool writes(Access a) {
    return a == colorWrite || a == depthWrite || a == computeWrite || a == accelerationWrite ||
           a == transferWrite;
}

bool supports(const Resource& r, Access a) {
    const auto f = r.description.format;
    switch (a) {
        case colorWrite:
            return f == Format::hdr || f == Format::surface || f == Format::metadata ||
                   f == Format::mask;
        case depthRead:
        case depthWrite: return f == Format::depth;
        case sample:
        case computeSample: return f != Format::buffer;
        case transferRead: return true;
        case present:
        case acquired: return f == Format::surface && r.lifetime == Lifetime::external;
        case uniformRead:
        case computeRead:
        case computeWrite:
        case fragmentRead:
        case vertexRead:
        case indirectRead:
        case transferWrite:
        case accelerationInput:
        case accelerationWrite:
        case rayQueryRead:
        case hostRead: return f == Format::buffer;
        default: return false;
    }
}

bool valid(const Resource& r) {
    const auto [format, w, h] = r.description;
    if (format == Format::buffer) {
        if (w || h || r.lifetime == Lifetime::transient || r.lifetime == Lifetime::history)
            return false;
    } else if (!w || !h || uint64_t(w) * h > UINT64_MAX / 8)
        return false;
    return r.initial == undefined ||
           (r.lifetime != Lifetime::transient && supports(r, r.initial) && r.initial != present);
}

uint64_t bytes(Description d) {
    return uint64_t(d.width) * d.height *
           (d.format == Format::mask                                  ? 1
            : d.format == Format::hdr || d.format == Format::metadata ? 8
                                                                      : 4);
}

// Allocate on first use, in schedule order. Ending at this step still counts as
// overlap, even when the consumer and the new writer occur in the same pass.
bool place(Plan& plan) {
    std::vector<uint32_t> last;
    for (uint32_t i = 0; i < plan.steps.size(); ++i) {
        for (auto use : plan.steps[i].uses) {
            auto& r = plan.resources[index(use.resource)];
            if (r.lifetime != Lifetime::transient) continue;
            if (use.access == transferRead) plan.transients[r.physical].transfer_source = true;
            if (r.first != i) continue;
            const uint64_t size = bytes(r.description);
            if (UINT64_MAX - plan.unaliased_bytes < size) return false;
            plan.unaliased_bytes += size;
            uint32_t slot = 0;
            while (slot < last.size() &&
                   (last[slot] >= i || plan.transients[slot].description != r.description))
                ++slot;
            if (slot == last.size()) {
                plan.transients.push_back({r.description});
                last.push_back(0);
                plan.transient_bytes += size;
            }
            last[slot] = r.last;
            r.physical = slot;
        }
    }
    return true;
}

void transitions(Plan& plan) {
    std::vector<Access> images(plan.transients.size(), undefined), states;
    for (const auto& r : plan.resources)
        states.push_back(r.initial);
    for (auto& step : plan.steps) {
        for (auto [id, next] : step.uses) {
            const auto& r = plan.resources[index(id)];
            // Track the backing image across logical lifetimes. A second writer
            // must wait for the final reader of the previous occupant.
            Access& prior = r.physical != unused ? images[r.physical] : states[index(id)];
            if (r.description.format == Format::buffer) {
                // Buffers have no layout. Keep the producing write as the source
                // for every consumer stage, including CPU indirect-count readback.
                if (prior != undefined && (writes(prior) || writes(next)))
                    step.barriers.push_back({id, prior, next});
                if (writes(next)) prior = next;
            } else {
                if (prior != next || writes(next)) step.barriers.push_back({id, prior, next});
                prior = next;
            }
        }
    }
}
}  // namespace

ResourceId Graph::resource(std::string name, Lifetime lifetime, Description description,
                           Access initial) {
    const auto id = static_cast<ResourceId>(resources_.size());
    resources_.push_back({std::move(name), lifetime, description, initial});
    return id;
}

PassId Graph::pass(std::string name, std::vector<Use> uses, bool sideEffect,
                   std::vector<PassId> after) {
    const auto id = static_cast<PassId>(passes_.size());
    passes_.push_back({std::move(name), std::move(uses), sideEffect, std::move(after)});
    return id;
}

Plan Graph::compile() const {
    auto fail = [](std::string error) {
        Plan plan;
        plan.error = std::move(error);
        return plan;
    };
    for (const auto& r : resources_) {
        if (!valid(r)) return fail("Invalid resource '" + r.name + "'");
    }
    const auto count = passes_.size();
    std::vector<uint32_t> writer(resources_.size(), unused), seen(resources_.size(), unused);
    std::vector<std::vector<uint32_t>> dependencies(count);
    std::vector<bool> live(count);
    for (uint32_t i = 0; i < count; ++i) {
        const auto& p = passes_[i];
        live[i]       = p.sideEffect;
        for (auto id : p.after) {
            if (index(id) >= count) return fail(p.name + ": invalid pass dependency");
            dependencies[i].push_back(index(id));
        }
        for (auto [id, access] : p.uses) {
            const auto n = index(id);
            if (n >= resources_.size()) return fail(p.name + ": invalid resource");
            const auto& r = resources_[n];
            if (access == Access::acquired || !supports(r, access))
                return fail(p.name + ": incompatible access to " + r.name);
            if (seen[n] == i) return fail(p.name + ": conflicting uses of " + r.name);
            seen[n] = i;
            if (!writes(access)) continue;
            if (writer[n] != unused)
                return fail(p.name + ": multiple writers for " + r.name + " (also " +
                            passes_[writer[n]].name + ")");
            writer[n] = i;
        }
    }

    for (uint32_t i = 0; i < count; ++i) {
        for (auto [id, access] : passes_[i].uses) {
            if (writes(access)) continue;
            const auto n  = index(id);
            const auto& r = resources_[n];
            if (writer[n] != unused)
                dependencies[i].push_back(writer[n]);
            else if (r.initial == Access::undefined || r.initial == Access::acquired)
                return fail(passes_[i].name + ": missing producer for " + r.name);
        }
    }

    // Validate the whole declaration, including dead branches. Prefer declaration
    // order among ready passes for reproducible capture and timing comparisons.
    std::vector<uint32_t> order;
    std::vector<bool> scheduled(count);
    while (order.size() < count) {
        uint32_t i = 0;
        while (i < count &&
               (scheduled[i] || !std::ranges::all_of(
                                    dependencies[i], [&](uint32_t dep) { return scheduled[dep]; })))
            ++i;
        if (i == count) {
            std::string message = "Cyclic pass dependencies:";
            for (uint32_t j = 0; j < count; ++j)
                if (!scheduled[j]) message += " " + passes_[j].name;
            return fail(message);
        }
        scheduled[i] = true;
        order.push_back(i);
    }
    for (auto it = order.rbegin(); it != order.rend(); ++it)
        if (live[*it])
            for (auto dep : dependencies[*it])
                live[dep] = true;

    Plan plan;
    plan.resources = resources_;
    std::vector<bool> presented(resources_.size());
    for (auto i : order) {
        const auto& p = passes_[i];
        if (!live[i]) {
            plan.removed.push_back(p.name);
            continue;
        }
        const uint32_t pos = static_cast<uint32_t>(plan.steps.size());
        for (auto [id, access] : p.uses) {
            auto& r = plan.resources[index(id)];
            if (presented[index(id)]) return fail(p.name + ": use after presentation of " + r.name);
            if (access == Access::present) presented[index(id)] = true;
            if (r.first == unused) r.first = pos;
            r.last = pos;
        }
        plan.steps.push_back({static_cast<PassId>(i), p.name, p.uses, {}});
    }
    if (!place(plan)) return fail("Transient byte count overflow");
    transitions(plan);
    return plan;
}
}  // namespace engine::graph
