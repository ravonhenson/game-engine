#ifndef FRAME_SET
#define FRAME_SET 0
#endif
// XYZ is the first absolute cell for scrolling grids or the world origin for fixed grids.
struct ProbeLevel { vec4 originSpacing; ivec4 shift; vec4 border; };
struct ProbeRegion { vec4 lowLight; vec4 highDistance; vec4 response; };
struct LocalShadowFace { vec4 originNear, sideTan, upTile, forwardRange; };
layout(set=FRAME_SET,binding=0) uniform Frame {
    mat4 viewProjection;
    vec4 eye, lightPosition, intensity;
    vec4 sun;       // direction to source, environment gain
    vec4 radiance;  // sun radiance, exposure
    vec4 options;   // shadows enabled, half-width, depth range, atlas tile size (0 for single)
    vec4 effectParams[8]; // application parameters shared by both fragment stages
    vec4 shadowCenter; // xyz shadow bounds center, w primary light radius squared
    uvec4 frameInfo; // history valid, primary light ID, sun ID, total local lights
    uvec4 clusterGrid; // tile counts XY, slice count (zero for all lights), tile side
    uvec4 clusterStorage; // mask groups per cell, pyramid tile offset, framebuffer width and height
    vec4 clusterDepth; // near, far, log2(near), log2 step
    mat4 previousViewProjection; // unjittered
    vec4 temporalJitter; // render-pixel jitter, render dimensions
    uvec4 temporalFrame; // output dimensions, debug view, flags and age or reference count (bits 16..31)
    vec4 probeOrigin; // first center in world space, spacing
    uvec4 probeGrid; // XYZ counts (zero disables the volume), LightingView
    uvec4 probeInfo; // levels, cells per level, adaptive, change regions
    vec4 probeCaps; // global caps on prior light and distance samples, steady limit, recovery frames
    ProbeLevel probeLevels[6];
    ProbeRegion probeRegions[16];
    vec4 probeFocus; // Continuous center and enable bit for scroll blending.
    vec4 probeResponse; // Source cap, unbounded light travel, light and distance cell budgets.
    vec4 primarySource; // Source radius, signed face address, casts, unused.
    vec4 localSettings; // Tile size, filter, sample count, depth bias in texels.
    LocalShadowFace localFaces[64];
};

// Shared with TemporalUniforms::Flag.
const uint temporalHasHistory=1u, frameAntialiasing=2u, temporalReactiveSky=4u,
           temporalResolveConfidence=8u, temporalTransparentLayers=16u,
           temporalRigidScene=32u, temporalFixedEye=64u, temporalFixedView=128u,
           temporalSteadyShading=256u, temporalChangedShading=512u,
           temporalSmallDepthChange=1024u;
bool frameFlag(uint flag) { return (temporalFrame.w&flag)!=0u; }

// Two vec4s per light preserve pointLights[2*i] and pointLights[2*i+1].rgb.
// The second half of the buffer stores direction and cone data in the same order.
// Points precede spots. intensity.w retains the point count for older surfaces.
layout(std430,set=FRAME_SET,binding=7) readonly buffer LightTable { vec4 pointLights[]; };
uint pointLightId(uint i) { return floatBitsToUint(pointLights[2u*i+1u].w); }
vec4 lightCone(uint i) { return pointLights[2u*(frameInfo.w+i)]; }
// Inner cone cosine, attenuation radius squared, source radius, face address.
// 0 has no map. 65 also disables visibility in the independent probe pass.
vec4 lightShape(uint i) { return pointLights[2u*(frameInfo.w+i)+1u]; }
uint clusterCount() { return clusterGrid.x*clusterGrid.y*clusterGrid.z; }
uint clusterIndex(uvec3 p) { return (p.z*clusterGrid.y+p.y)*clusterGrid.x+p.x; }

const float PI=3.14159265;
vec3 lightSpace(vec3 p) {
    vec3 z=normalize(sun.xyz);
    vec3 x=normalize(cross(abs(z.y)>.99?vec3(0,0,1):vec3(0,1,0),z));
    vec3 y=cross(z,x);
    p-=shadowCenter.xyz;
    return vec3(dot(p,x)/options.y,dot(p,y)/options.y,.5-dot(p,z)/options.z);
}

// Keep tile scales, offset and light axes in sync with vulkan/shadow_tile.h.
// The outer split covers the original world bounds. Keep its full depth range
// for all three tiles so distant buildings can still shadow nearby receivers.
float splitScale(uint split) {
    return split == 0u ? .2 : split == 1u ? .5 : 1.;
}
vec3 splitSpace(vec3 p, uint split) {
    if (split == 2u || options.w == 0.) return p;
    vec3 forward=vec3(viewProjection[0].w,viewProjection[1].w,viewProjection[2].w);
    float scale=splitScale(split);
    vec2 center=lightSpace(eye.xyz+forward*(.4*scale*options.y)).xy;
    float pitch=2.*scale/options.w;
    p.xy=(p.xy-round(center/pitch)*pitch)/scale;
    return p;
}

// Split indices 0..2 retain the directional atlas. Local faces have
// perspective depth 1 - near / z, with no finite far plane.
vec4 shadowPosition(vec3 worldPosition,uint selector) {
    if(selector<3u) return vec4(splitSpace(lightSpace(worldPosition),selector),1.);
    LocalShadowFace face=localFaces[selector-3u];
    vec3 d=worldPosition-face.originNear.xyz;
    float z=dot(d,face.forwardRange.xyz);
    vec2 xy=vec2(dot(d,face.sideTan.xyz),dot(d,face.upTile.xyz))/face.sideTan.w;
    return vec4(xy,z-face.originNear.w,z);
}

layout(set=FRAME_SET,binding=2) uniform sampler2D sky;
vec3 bandColor(vec2 uv,float band) {
    float h=textureSize(sky,0).y/7.;
    return textureLod(sky,vec2(uv.x,(band+clamp(uv.y,.5/h,1.-.5/h))/7.),0.).rgb;
}
vec3 environment(vec3 dir,float band) {
    vec2 uv=vec2(atan(dir.z,dir.x)/(2.*PI),asin(clamp(dir.y,-1.,1.))/PI)+.5;
    return mix(bandColor(uv,floor(band)),bandColor(uv,ceil(band)),fract(band))*sun.w;
}
