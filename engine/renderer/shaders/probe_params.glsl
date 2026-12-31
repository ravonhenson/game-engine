// Mirrors RayFrame::Parameters. Live passes share the actual traced directions.
// Device addresses avoid rebinding descriptors when the history buffers swap.
#include "probe_data.glsl"
layout(buffer_reference, std430, buffer_reference_align=4) buffer Directions { float xyz[]; };
layout(buffer_reference, std430, buffer_reference_align=4) readonly buffer Posed { float xyz[]; };
layout(buffer_reference, std430, buffer_reference_align=16) readonly buffer Palette { mat4 joints[]; };
struct HitMaterial {
    mat4 model;
    vec3 tint;
    float emission;
    vec3 glow;
    float metallic;
    float roughness;
    float normalScale;
    uint normalMap;
    uint metalRough;
    uint emissiveMap;
    uint jointBase;
    uvec2 padding;
};
layout(buffer_reference, std430, buffer_reference_align=16) readonly buffer Materials { HitMaterial entries[]; };
struct Observation {
    vec3 light;
    float distance;
    vec3 emission;
    float padding;
};
layout(buffer_reference, std430, buffer_reference_align=16) buffer Observations { Observation rays[]; };
layout(buffer_reference, std430, buffer_reference_align=16) readonly buffer Previous { ProbeData data[]; };
layout(buffer_reference, std430, buffer_reference_align=16) writeonly buffer Volume { ProbeData data[]; };
layout(buffer_reference,std430,buffer_reference_align=16) buffer Placements {
    uint totals[4];
    ProbePlacement entries[];
};
layout(push_constant) uniform Parameters {
    vec3 origin;
    float spacing;
    uvec3 counts;
    uint seed;
    uint pass;
    float maxDistance;
    uint visibilityMask;
    uint storeDirections;
    Directions directions;
    Posed positions;
    Materials materials;
    Palette palette;
    Observations observations;
    Previous previous;
    Volume volume;
    float historyWeight;
    uint analyticSky;
    Placements placements;
    uint flags; // bit 0 placement, bit 1 counters, bit 2 absolute cells, bit 3 diagnostic rays
    uint level;
} params;

ProbePlacement placementOf(uint probe) {
    if((params.flags&1u)!=0u) return params.placements.entries[probe];
    return ProbePlacement(vec3(0),PROBE_VALID);
}
// Classification is always repeated so a previously inactive cell can recover.
// A full diagnostic capture preserves all 64 ray records at their usual indices.
bool skipProbe(ProbePlacement placement) {
    return placement.state==PROBE_INACTIVE && (params.flags&8u)==0u;
}
uint levelBase() { return params.level*params.counts.x*params.counts.y*params.counts.z; }
uvec3 probeCell(uint probe) {
    uvec3 n=params.counts;
    uint i=probe-levelBase();
    return uvec3(i%n.x,i/n.x%n.y,i/n.x/n.y);
}
vec3 nominalCenter(uint probe) {
    uvec3 cell=probeCell(probe);
    // Keep the same world-space rounding for a cell through every scroll.
    precise vec3 p=(params.flags&4u)!=0u ? (params.origin+vec3(cell))*params.spacing
                                       : params.origin+vec3(cell)*params.spacing;
    return p;
}

vec3 rayDirection(uint index) {
    uint i=index*3u;
    return vec3(params.directions.xyz[i],params.directions.xyz[i+1u],params.directions.xyz[i+2u]);
}
