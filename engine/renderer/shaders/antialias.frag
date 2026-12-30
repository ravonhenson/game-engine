#version 450
#extension GL_GOOGLE_include_directive : require
#include "frame.glsl"
#include "spatial.glsl"
layout(location=0) out vec4 pixel;

void main() {
    vec2 p=gl_FragCoord.xy*(temporalJitter.zw/vec2(temporalFrame.xy));
    pixel=vec4(frameFlag(frameAntialiasing) ? spatialAA(p) : sampleAt(p),1.);
}
