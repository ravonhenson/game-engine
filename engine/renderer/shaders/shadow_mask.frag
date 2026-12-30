#version 450
#extension GL_GOOGLE_include_directive : require
#include "opacity.glsl"
layout(set=1,binding=0) uniform sampler2D albedo;
layout(location=0) in vec2 texCoord;
layout(location=1) in float vertexOpacity;
layout(location=2) flat in uint flags;
void main() {
    materialOpacity(flags,texture(albedo,texCoord).a*vertexOpacity);
}
