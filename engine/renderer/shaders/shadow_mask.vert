#version 450
#extension GL_GOOGLE_include_directive : require
#include "frame.glsl"
layout(location=0) in vec3 position;
layout(location=2) in vec2 uv;
layout(location=6) in vec4 vertexColor;
#include "instances.glsl"
layout(location=0) out vec2 texCoord;
layout(location=1) out float vertexOpacity;
layout(location=2) flat out uint flags;
void main() {
    loadObject();
    texCoord=uv*parameters.x;
    vertexOpacity=(batch.x&4u)!=0u ? vertexColor.a : 1.;
    flags=batch.x;
    vec3 p=lightSpace((objectTransform()*vec4(position,1)).xyz);
    gl_Position=vec4(splitSpace(p,batch.w),1);
}
