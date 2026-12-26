#version 450
#extension GL_GOOGLE_include_directive : require
#include "resolve.glsl"

void main() {
    vec4 source = texelFetch(hdr, ivec2(gl_FragCoord.xy), 0);
    pixel = vec4(source.a == 0. ? effectParams[7].rgb : source.bgr, 1.);
}
