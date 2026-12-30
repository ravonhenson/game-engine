#version 450
#extension GL_GOOGLE_include_directive : require
#include "resolve.glsl"

void main() {
    ivec2 at = ivec2(gl_FragCoord.xy);
    if (effectParams[0].x > 0.) {
        pixel = vec4(toneMap(texelFetch(hdr, at, 0).rgb), 1.);
    } else if (historyValid()) {
        pixel = vec4(toneMap(texelFetch(previousHdr, at, 0).rgb), 1.);
    } else {
        pixel = vec4(1., 0., 1., 1.);
    }
}
