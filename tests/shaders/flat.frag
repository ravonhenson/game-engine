#version 450
#extension GL_GOOGLE_include_directive : require
#include "surface.glsl"

void main() {
    pixel = vec4(materialParams, 1.);
}
