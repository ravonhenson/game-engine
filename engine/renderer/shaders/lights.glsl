// Shared by the built-in and application surface shaders. The cluster index
// uses the fragment's own depth, including for transparent geometry.
layout(std430,set=0,binding=8) readonly buffer ClusterLists { uint clusterEntries[]; };

// Each nonempty group stores its base and a 32-bit mask. Iterate set bits
// in order, so every shader accumulates in the order of the light table.
struct LightList {
    uint count;
    uint nextEntry;
    uint base;
    uint mask;
};

LightList fragmentLights() {
    if (clusterGrid.z!=0u) {
        float z=(-log2(gl_FragCoord.w)-clusterDepth.z)/clusterDepth.w;
        uvec2 tile=uvec2(gl_FragCoord.xy)/clusterGrid.w;
        uint slice=uint(clamp(floor(z),0.,float(clusterGrid.z-1u)));
        uint cluster=clusterIndex(uvec3(tile,slice));
        uint count=clusterEntries[cluster];
        if ((count&0x80000000u)==0u) return LightList(count,clusterCount()+cluster,0u,0u);
        // Overflow, or a fragment reaching a supposedly occluded cluster.
        // In both cases evaluate the complete list in submission order.
    }
    return LightList(frameInfo.w,0u,0u,0u);
}

// Call once per iteration, for exactly list.count entries.
uint nextLight(inout LightList list) {
    if (list.nextEntry==0u) return list.base++;
    if (list.mask==0u) {
        list.base=clusterEntries[list.nextEntry];
        list.mask=clusterEntries[list.nextEntry+clusterCount()];
        list.nextEntry+=2u*clusterCount();
    }
    uint index=list.base+findLSB(list.mask);
    list.mask&=list.mask-1u;
    return index;
}

#include "punctual.glsl"
#include "local_shadows.glsl"

bool sampleLight(uint i,vec3 position,vec3 normal,out vec3 direction,out vec3 incoming) {
    float weight=lightWeight(i,position,direction);
    if(weight<=0.) return false;
    incoming=pointLights[2u*i+1u].rgb*weight*
        localVisibility(position,normal,direction,lightShape(i).zw);
    return true;
}

// Custom surfaces may omit their geometric normal for the original API.
bool sampleLight(uint i,vec3 position,out vec3 direction,out vec3 incoming) {
    return sampleLight(i,position,vec3(0),direction,incoming);
}
