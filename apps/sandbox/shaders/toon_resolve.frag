#version 450
#extension GL_GOOGLE_include_directive : require
#include "resolve.glsl"

#include "toon_resolve.glsl"

void main() {
    pixel=vec4(resolveToon(),1.);
}
