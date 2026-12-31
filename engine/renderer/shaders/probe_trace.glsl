#include "probe_params.glsl"

// Read the raster mesh pages in place. assets::Vertex has 19 four-byte words.
layout(buffer_reference, std430, buffer_reference_align=4) readonly buffer Words { uint data[]; };
struct RayObject {
    Words vertices;
    Words indices;
    uvec4 ids;       // object, material, base-color descriptor, flags
    vec3 alpha;      // tiling, factor, cutoff
    uint vertexBase; // UINT_MAX uses the original static mesh
};
struct RayHit {
    vec3 normal;
    float distance;
    uvec4 ids;       // draw, original primitive, object, material
    vec2 bary;
    uint front;
    uint mask;
};
layout(set=0,binding=0) uniform accelerationStructureEXT objects;
layout(set=0,binding=1,std430) readonly buffer Geometry { float sphere[192]; RayObject table[]; };
layout(set=0,binding=3) uniform sampler2D maps[];

uint scramble(uint a) {
    a ^= a >> 16;
    a *= 0x7feb352du;
    a ^= a >> 15;
    a *= 0x846ca68bu;
    return a ^ (a >> 16);
}
float uniform01(uint v) { return float(v >> 8u) * (1. / 16777216.); }

uint rayKey(uint key,uint lane) {
    return scramble((key^0xcafef00du)+(params.pass*64u+lane)*0x9e3779b9u);
}
uvec3 verticesOf(Words indices, uint primitive) {
    uint first=3u*primitive;
    return uvec3(indices.data[first],indices.data[first+1u],indices.data[first+2u]);
}
vec3 position(RayObject obj, uint v) {
    if (obj.vertexBase!=0xffffffffu) {
        uint i=(obj.vertexBase+v)*3u;
        return vec3(params.positions.xyz[i],params.positions.xyz[i+1u],params.positions.xyz[i+2u]);
    }
    uint i=19u*v;
    return uintBitsToFloat(uvec3(obj.vertices.data[i],obj.vertices.data[i+1u],obj.vertices.data[i+2u]));
}
vec3 opacityAttributes(Words vertices, uint v) {
    uint i=19u*v;
    vec2 uv=uintBitsToFloat(uvec2(vertices.data[i+6u],vertices.data[i+7u]));
    return vec3(uv,float(vertices.data[i+18u]>>24u)/255.);
}
vec4 mapAt(uint id, ivec2 xy) {
    return texelFetch(maps[nonuniformEXT(id)],xy,0);
}
// The reference uses bilinear repeat at mip zero. Explicit weights also avoid
// implementation-dependent fractional filtering precision at a mask threshold.
vec4 sampleMap(uint id, vec2 uv) {
    if (id==0u) return vec4(1);
    ivec2 size=textureSize(maps[nonuniformEXT(id)],0);
    vec2 p=fract(uv)*vec2(size)-.5;
    ivec2 a=(ivec2(floor(p))+size)%size, b=(a+1)%size;
    vec2 t=fract(p);
    return mix(mix(mapAt(id,a),mapAt(id,ivec2(b.x,a.y)),t.x),
               mix(mapAt(id,ivec2(a.x,b.y)),mapAt(id,b),t.x),t.y);
}
bool accepts(uint index,uint primitive,vec2 bary,uint key) {
    RayObject obj=table[index];
    if ((obj.ids.w&3u)==0u) return true; // A non-caster can still be a primary hit.
    uvec3 v=verticesOf(obj.indices,primitive);
    vec3 attr=opacityAttributes(obj.vertices,v.x)*(1.-bary.x-bary.y)
             +opacityAttributes(obj.vertices,v.y)*bary.x+opacityAttributes(obj.vertices,v.z)*bary.y;
    float vertex=(obj.ids.w&4u)!=0u ? attr.z : 1.;
    float a=sampleMap(obj.ids.z,attr.xy*obj.alpha.x).a*vertex*obj.alpha.y;
    if ((obj.ids.w&3u)==1u) return a>=obj.alpha.z;
    // Per-triangle random value, independent of the order of candidates.
    return a>uniform01(scramble(key^scramble(index)^(primitive*0x85ebca6bu)));
}
