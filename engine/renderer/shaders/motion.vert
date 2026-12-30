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
layout(location=3) out vec4 previousClip;
layout(location=4) flat out uvec2 correspondence;

// See MotionHistory::prepare. Addresses are in 16-byte words, zero is absent.
layout(std430,set=2,binding=5) readonly buffer Motion { uvec4 past[]; };
mat4 matrixAt(uint i) {
    return mat4(uintBitsToFloat(past[i]),uintBitsToFloat(past[i+1u]),
                uintBitsToFloat(past[i+2u]),uintBitsToFloat(past[i+3u]));
}

void main() {
    mat4 transform=objectTransform();
    vec3 world=(transform*vec4(position,1)).xyz;
    gl_Position=viewProjection*vec4(world,1);
    texCoord=uv*parameters.x;
    vertexOpacity=(batch.x&4u)!=0u ? vertexColor.a : 1.;
    flags=batch.x;

    bool actor=(batch.x&1u)!=0u;
    uint record=batch.w, lod=0u;
    if(actor) {
        record=(batch.w>>1u)+3u*indices[batch.y+gl_InstanceIndex];
        lod=batch.w&1u;
    }
    uvec4 header=past[record];
    uint address=header[2u+lod];
    correspondence=uvec2((header.x+lod)|(address&0x80000000u),0u);
    previousClip=vec4(0.);
    if(header.y==0u || address==0u || (address&0x80000000u)!=0u) return;

    mat4 old=matrixAt(address);
    uint vertices=header.w;
    if(actor) {
        vec4 placement=uintBitsToFloat(past[record+1u]);
        uvec4 details=past[record+2u];
        old=instancePlacement(placement.xyz,placement.w,uintBitsToFloat(details.x))*old;
        vertices=details[2u+lod];
        if(batch.z>0u) {
            uvec4 j=details.y+4u*joints;
            mat4 skin=weights.x*matrixAt(j.x);
            if(weights.y>0.) skin+=weights.y*matrixAt(j.y);
            if(weights.z>0.) skin+=weights.z*matrixAt(j.z);
            if(weights.w>0.) skin+=weights.w*matrixAt(j.w);
            old*=skin;
        }
    }
    vec3 local=position;
    if(vertices!=0u) local=uintBitsToFloat(past[vertices+gl_VertexIndex]).xyz;
    vec3 previousWorld=(old*vec4(local,1)).xyz;
    previousClip=previousViewProjection*vec4(previousWorld,1);
    correspondence.y=header.y+lod;
}
