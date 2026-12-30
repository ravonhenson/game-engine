#version 450
#extension GL_GOOGLE_include_directive : require
#include "resolve.glsl"

void main() {
    vec4 source=texelFetch(hdr,ivec2(gl_FragCoord.xy),0);
    vec3 linear=source.rgb;
    if(source.a<1.) linear+=environment(skyDirection(),0.)*(1.-source.a);
    pixel=vec4(toneMap(linear),1.);
}
