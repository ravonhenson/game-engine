#version 450
#extension GL_GOOGLE_include_directive : require
#include "frame.glsl"
layout(location=0) in vec3 position;
layout(location=1) in vec3 normal;
layout(location=2) in vec2 uv;
layout(location=3) in vec4 tangent;
layout(push_constant) uniform Object { mat4 model; vec4 tint, parameters, maps; };
layout(location=0) out vec3 worldNormal;
layout(location=1) out vec2 texCoord;
layout(location=2) out vec4 color;
layout(location=3) out vec3 world;
layout(location=4) out vec4 worldTangent;
layout(location=5) out vec4 surface;
layout(location=6) flat out vec3 materialParams;
void main() {
    materialParams=maps.yzw;
    world = (model * vec4(position,1)).xyz;
    worldNormal = transpose(inverse(mat3(model))) * normal;
    texCoord = uv * parameters.x;
    color = tint;
    worldTangent=vec4(mat3(model)*tangent.xyz,tangent.w*sign(determinant(mat3(model))));
    surface=vec4(parameters.yzw,maps.x);
    gl_Position = viewProjection * vec4(world,1);
}
