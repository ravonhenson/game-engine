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
} params;

vec3 rayDirection(uint index) {
    uint i=index*3u;
    return vec3(params.directions.xyz[i],params.directions.xyz[i+1u],params.directions.xyz[i+2u]);
}
