#version 450
#extension GL_GOOGLE_include_directive : require
#include "frame.glsl"
#include "opacity.glsl"
#include "motion_depth.glsl"
layout(early_fragment_tests) in;
#include "texture_table.glsl"
layout(set=0,binding=9) uniform sampler2D vectors;
layout(set=0,binding=10) uniform usampler2D surfaces;
layout(location=0) in vec2 texCoord;
layout(location=1) in float vertexOpacity;
layout(location=2) flat in uint flags;
layout(location=3) in vec4 previousClip;
layout(location=4) flat in uvec2 correspondence;
layout(location=0) out float trust;

void main() {
    vec2 depth=motionDepth(previousClip.w);
    float coverage=materialOpacity(flags,texture(albedo,texCoord).a*vertexOpacity);
    if(coverage<=0.) discard;
    // MIN blending keeps the most restrictive decision of all visible layers.
    trust=0.;
    if(correspondence.y==0u || !(previousClip.w>1e-6) ||
       any(isnan(previousClip)) || any(isinf(previousClip))) return;
    ivec2 at=ivec2(gl_FragCoord.xy);
    uvec2 ids=texelFetch(surfaces,at,0).xy;
    if(ids.x==0u || ids.y==0u || (ids.x&0x80000000u)!=0u) return;
    // Rigid glass and the scene behind it can reproject together even
    // at very different depths. Require their measured motions to agree.
    // For changing content retain only close, coherent decals.
    vec4 v=texelFetch(vectors,at,0);
    if(!frameFlag(temporalSteadyShading) &&
       (ids.x==1u || any(greaterThan(abs(v.zw-depth),vec2(.075))))) return;
    vec2 now=(gl_FragCoord.xy-temporalJitter.xy)/temporalJitter.zw;
    vec2 prior=.5*(previousClip.xy/previousClip.w+1.);
    float delta=length((now-prior)*vec2(temporalFrame.xy)-v.xy);
    trust=.96*(1.-smoothstep(.08,.5,delta));
}
