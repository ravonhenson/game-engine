#version 450
#extension GL_GOOGLE_include_directive : require
#include "frame.glsl"
layout(location=0) in vec3 position;
#include "instances.glsl"
void main() {
    loadObject();
    vec3 p=lightSpace((objectTransform()*vec4(position,1)).xyz);
    gl_Position=vec4(splitSpace(p,batch.w),1);
}
