#version 450
#extension GL_GOOGLE_include_directive : require
#include "frame.glsl"
layout(location=0) in vec3 position;
layout(location=1) in vec3 normal;
layout(location=2) in vec2 uv;
layout(location=3) in vec4 tangent;
#include "instances.glsl"
layout(location=6) in vec4 vertexColor;
layout(location=0) out vec3 worldNormal;
layout(location=1) out vec2 texCoord;
layout(location=2) out vec4 color;
layout(location=3) out vec3 world;
layout(location=4) out vec4 worldTangent;
layout(location=5) out vec4 surface;
layout(location=6) flat out vec3 materialParams;
layout(location=7) flat out uint surfaceFlags;
layout(location=8) out float vertexOpacity;
layout(location=9) flat out uvec3 sceneIds;
void main() {
    loadObject();
    surfaceFlags=batch.x;
    vertexOpacity=(batch.x&4u)!=0u ? vertexColor.a : 1.;
    mat4 transform = objectTransform(sceneIds.x);
    sceneIds.yz=surfaceIds;
    if ((pushed.batch.x&129u)==1u) {
        uvec4 ids=records[batch.w/2u];
        sceneIds.yz=(batch.w&1u)==0u ? ids.xy : ids.zw;
    }
    materialParams=maps.yzw;
    world = (transform * vec4(position,1)).xyz;
    worldNormal = transpose(inverse(mat3(transform))) * normal;
    texCoord = uv * parameters.x;
    color = tint;
    if((batch.x&4u)!=0u) color.rgb*=vertexColor.rgb;
    worldTangent=vec4(mat3(transform)*tangent.xyz,tangent.w*sign(determinant(mat3(transform))));
    surface=vec4(parameters.yzw,maps.x);
    gl_Position = viewProjection * vec4(world,1);
}
