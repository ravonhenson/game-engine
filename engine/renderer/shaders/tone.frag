#version 450
#extension GL_GOOGLE_include_directive : require
#include "resolve.glsl"

void main() {
    vec4 source=texelFetch(hdr,ivec2(gl_FragCoord.xy),0);
    vec3 linear=source.a==0.?environment(skyDirection(),0.):source.rgb;
    pixel=vec4(toneMap(linear),1.);
}
