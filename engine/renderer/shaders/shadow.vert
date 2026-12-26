#version 450
#extension GL_GOOGLE_include_directive : require
#include "frame.glsl"
layout(location=0) in vec3 position;
layout(push_constant) uniform Object { mat4 model; };
void main() {
    gl_Position=vec4(lightSpace((model*vec4(position,1)).xyz),1);
}
