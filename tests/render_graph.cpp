#include "engine/render_graph.h"

#include <iostream>

#define CHECK(...)                                                                                \
    do {                                                                                          \
        if (!(__VA_ARGS__)) {                                                                     \
            std::cerr << "Render graph check failed " << __LINE__ << " " << #__VA_ARGS__ << "\n"; \
            return 1;                                                                             \
        }                                                                                         \
    } while (false)

using namespace engine::graph;
using enum Access;
using enum Lifetime;
constexpr Description rgba{Format::hdr, 64, 32};
constexpr Description back{Format::surface, 64, 32};
constexpr Description buffer{Format::buffer};

int main() {
    // A diagnostic copy roots both upstream passes even if declared first.
    Graph probes;
    auto placements = probes.resource("placements", external, buffer, accelerationInput);
    auto tlas       = probes.resource("top", external, buffer);
    auto hits       = probes.resource("hits", external, buffer);
    auto query      = probes.pass("query", {{tlas, rayQueryRead}, {hits, computeWrite}});
    auto build = probes.pass("build", {{placements, accelerationInput}, {tlas, accelerationWrite}});
    auto unusedProbes = probes.compile();
    CHECK(unusedProbes && unusedProbes.steps.empty() && unusedProbes.removed.size() == 2);
    probes.pass("copy", {{hits, transferRead}}, true);
    auto rays = probes.compile();
    CHECK(rays && rays.steps.size() == 3 && rays.steps[0].id == build && rays.steps[1].id == query);
    CHECK(rays.steps[1].barriers.size() == 1 && rays.steps[1].barriers[0].resource == tlas &&
          rays.steps[1].barriers[0].before == accelerationWrite &&
          rays.steps[1].barriers[0].after == rayQueryRead);
    CHECK(rays.steps[2].barriers.size() == 1 && rays.steps[2].barriers[0].before == computeWrite &&
          rays.steps[2].barriers[0].after == transferRead);
    Graph temporal;
    auto velocity   = temporal.resource("velocity", transient, rgba);
    auto identity   = temporal.resource("identity", transient, {Format::metadata, 64, 32});
    auto confidence = temporal.resource("confidence", transient, {Format::mask, 64, 32});
    temporal.pass("vectors", {{velocity, colorWrite}, {identity, colorWrite}});
    temporal.pass("confidence", {{velocity, sample}, {identity, sample}, {confidence, colorWrite}});
    temporal.pass("temporal", {{velocity, sample}, {identity, sample}, {confidence, sample}}, true);
    const auto temporalPlan = temporal.compile();
    CHECK(temporalPlan && temporalPlan.transients.size() == 3);
    CHECK(temporalPlan.transient_bytes == 64 * 32 * (8 + 8 + 1));
    Graph g;
    auto a           = g.resource("a", transient, rgba);
    auto b           = g.resource("b", transient, rgba);
    auto c           = g.resource("c", transient, rgba);
    auto prev        = g.resource("previous", history, rgba, sample);
    auto depth       = g.resource("depth", transient, {Format::depth, 64, 32});
    auto swap        = g.resource("window", external, back, acquired);
    auto unusedImage = g.resource("unused", transient, back);
    auto output      = g.pass("present", {{swap, present}}, true);
    auto resolve     = g.pass("resolve", {{c, sample}, {prev, sample}, {swap, colorWrite}});
    g.pass("dead branch", {{a, sample}, {unusedImage, colorWrite}});
    auto filter = g.pass("filter", {{b, sample}, {c, colorWrite}});
    auto blur   = g.pass("blur", {{a, sample}, {depth, sample}, {b, colorWrite}});
    auto draw   = g.pass("scene", {{a, colorWrite}, {depth, depthWrite}});
    auto p      = g.compile();
    CHECK(p && p.steps.size() == 5 && p.removed == std::vector<std::string>{"dead branch"});
    CHECK(p.steps[0].id == draw && p.steps[1].id == blur && p.steps[2].id == filter);
    CHECK(p.steps[3].id == resolve && p.steps[4].id == output);
    CHECK(p.resources[index(a)].first == 0 && p.resources[index(a)].last == 1);
    CHECK(p.resources[index(c)].first == 2 && p.resources[index(c)].last == 3);
    CHECK(p.resources[index(unusedImage)].first == unused);
    CHECK(p.resources[index(prev)].physical == unused &&
          p.resources[index(swap)].physical == unused);
    CHECK(p.resources[index(a)].physical == p.resources[index(c)].physical);
    CHECK(p.resources[index(a)].physical != p.resources[index(b)].physical);
    CHECK(p.transients.size() == 3 && p.transient_bytes == 64 * 32 * (8 + 8 + 4));
    CHECK(p.unaliased_bytes == 64 * 32 * (8 + 8 + 8 + 4));
    CHECK(p.steps[2].barriers.size() == 2);
    const auto& reuse = p.steps[2].barriers[1];
    CHECK(reuse.resource == c && reuse.before == sample && reuse.after == colorWrite);
    CHECK(p.steps[3].barriers.size() == 2 && p.steps[3].barriers.back().before == acquired);
    CHECK(p.steps[4].barriers.front().before == colorWrite &&
          p.steps[4].barriers.front().after == present);
    CHECK(g.compile().transients == p.transients);

    Graph ordering;
    auto small  = ordering.resource("small", transient, {Format::hdr, 32, 64});
    auto first  = ordering.resource("first", transient, rgba);
    auto second = ordering.resource("second", transient, rgba);
    auto f      = ordering.pass("clear", {{first, colorWrite}});
    auto s      = ordering.pass("new", {{small, colorWrite}}, false, {f});
    ordering.pass("export", {{second, colorWrite}}, true, {s});
    auto q = ordering.compile();
    CHECK(q && q.steps.size() == 3 && q.transients.size() == 2);
    CHECK(q.steps.back().barriers.front().before == colorWrite);

    Graph compute;
    auto args = compute.resource("args", persistent, buffer);
    auto ids  = compute.resource("ids", persistent, buffer);
    compute.pass("cull", {{args, computeWrite}, {ids, computeWrite}});
    compute.pass("draw", {{args, indirectRead}, {ids, vertexRead}}, true);
    compute.pass("readback", {{args, hostRead}}, true);
    auto r = compute.compile();
    CHECK(r && r.steps[0].barriers.empty() && r.steps[1].barriers.size() == 2);
    CHECK(r.steps[2].barriers.front().before == computeWrite &&
          r.steps[2].barriers.front().after == hostRead);
    CHECK(!r.transient_bytes);

    Graph lighting;
    auto pre   = lighting.resource("prepass", transient, {Format::depth, 71, 39});
    auto hz    = lighting.resource("hierarchy", persistent, buffer);
    auto lists = lighting.resource("lists", persistent, buffer);
    lighting.pass("depth", {{pre, depthWrite}});
    lighting.pass("pyramid", {{pre, depthRead}, {hz, computeWrite}});
    lighting.pass("assignment", {{hz, computeRead}, {lists, computeWrite}});
    lighting.pass("color", {{pre, depthRead}, {lists, fragmentRead}}, true);
    lighting.pass("report", {{lists, transferRead}}, true);
    auto lit = lighting.compile();
    CHECK(lit && lit.steps.size() == 5 && lit.transients.size() == 1);
    CHECK(lit.steps[1].barriers.front().before == depthWrite &&
          lit.steps[1].barriers.front().after == depthRead);
    CHECK(lit.steps[2].barriers.front().before == computeWrite &&
          lit.steps[2].barriers.front().after == computeRead);
    CHECK(lit.steps[3].barriers.size() == 1 && lit.steps[3].barriers.front().after == fragmentRead);
    CHECK(lit.steps[4].barriers.front().before == computeWrite &&
          lit.steps[4].barriers.front().after == transferRead);
    lighting.pass("bad depth", {{lists, depthRead}}, true);
    CHECK(!lighting.compile());

    Graph invalid;
    auto x = invalid.resource("input", transient, rgba);
    auto y = invalid.resource("result", transient, rgba);
    invalid.pass("read", {{x, sample}, {y, colorWrite}}, true);
    CHECK(invalid.compile().error.find("missing producer for input") != std::string::npos);
    invalid.pass("feedback", {{y, sample}, {x, colorWrite}});
    CHECK(invalid.compile().error.find("Cyclic") != std::string::npos);
    auto duplicate = g;
    duplicate.pass("second", {{b, colorWrite}});
    CHECK(duplicate.compile().error.find("multiple writers") != std::string::npos);
    auto conflict = g;
    conflict.pass("read write", {{a, sample}, {a, colorWrite}});
    CHECK(!conflict.compile());
    auto invalidRead = g;
    invalidRead.pass("bad access", {{depth, indirectRead}});
    CHECK(!invalidRead.compile());
    auto afterPresent = g;
    afterPresent.pass("too late", {{swap, transferRead}}, true, {output});
    CHECK(!afterPresent.compile());
    Graph missing;
    missing.pass("bad handle", {{ResourceId::invalid, sample}});
    CHECK(!missing.compile());
    Graph dependency;
    dependency.pass("bad dependency", {}, true, {PassId::invalid});
    CHECK(!dependency.compile());
    Graph badSize;
    badSize.resource("empty", transient, {Format::surface, 0, 1});
    CHECK(!badSize.compile());
    Graph overflow;
    overflow.resource("huge", transient, {Format::hdr, UINT32_MAX, UINT32_MAX});
    CHECK(!overflow.compile());
    Graph uninitialized;
    auto window = uninitialized.resource("window", external, back, acquired);
    uninitialized.pass("present", {{window, present}}, true);
    CHECK(!uninitialized.compile());
    Graph dead;
    dead.pass("dead pass", {});
    CHECK(dead.compile().steps.empty() && dead.compile().removed.size() == 1);
    return 0;
}
