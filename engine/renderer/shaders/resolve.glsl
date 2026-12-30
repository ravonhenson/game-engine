#include "frame.glsl"
layout(set=0,binding=3) uniform sampler2D hdr;
layout(set=0,binding=4) uniform sampler2D sceneDepth;
layout(set=0,binding=6) uniform sampler2D previousHdr;
layout(location=0) out vec4 pixel;

// Only sample previousHdr when true. Its coordinates and encoding match hdr.
bool historyValid() { return frameInfo.x!=0u; }

// Eye-relative position at the nearest opaque surface, or the far plane on a miss.
vec3 sceneOffset() {
    vec2 clip=gl_FragCoord.xy/vec2(textureSize(sceneDepth,0))*2.-1.;
    float depth=texelFetch(sceneDepth,ivec2(gl_FragCoord.xy),0).r;
    vec4 point=inverse(viewProjection)*vec4(clip,depth,1.);
    return point.xyz/point.w-eye.xyz;
}

vec3 skyDirection() {
    vec2 clip=gl_FragCoord.xy/vec2(textureSize(hdr,0))*2.-1.;
    vec4 farPoint=inverse(viewProjection)*vec4(clip,1,1);
    return normalize(farPoint.xyz/farPoint.w-eye.xyz);
}

vec3 toneMap(vec3 linear) {
    vec3 x=linear*radiance.a;
    return clamp((x*(2.51*x+.03))/(x*(2.43*x+.59)+.14),0.,1.);
}
