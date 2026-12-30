#version 450
#extension GL_GOOGLE_include_directive : require
#include "frame.glsl"
#include "instances.glsl"
layout(location=0) in vec3 position;
layout(location=2) in vec2 uv;
layout(location=6) in vec4 vertexColor;
layout(location=0) out vec2 texCoord;
layout(location=1) out float vertexOpacity;
layout(location=2) flat out uint flags;
void main() {
    loadObject();
    // Match scene.vert for ordinary, instanced and skinned geometry.
    mat4 transform=objectTransform();
    vec3 world=(transform*vec4(position,1)).xyz;
    gl_Position=viewProjection*vec4(world,1);
    texCoord=uv*parameters.x;
    vertexOpacity=(batch.x&4u)!=0u ? vertexColor.a : 1.;
    flags=batch.x;
}
