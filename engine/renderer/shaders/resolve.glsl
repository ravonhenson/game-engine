#include "frame.glsl"
layout(set=0,binding=3) uniform sampler2D hdr;
layout(location=0) out vec4 pixel;

vec3 skyDirection() {
    vec2 clip=gl_FragCoord.xy/vec2(textureSize(hdr,0))*2.-1.;
    vec4 farPoint=inverse(viewProjection)*vec4(clip,1,1);
    return normalize(farPoint.xyz/farPoint.w-eye.xyz);
}

vec3 toneMap(vec3 linear) {
    vec3 x=linear*radiance.a;
    return clamp((x*(2.51*x+.03))/(x*(2.43*x+.59)+.14),0.,1.);
}
