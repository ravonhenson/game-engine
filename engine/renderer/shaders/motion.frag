#version 450
#extension GL_GOOGLE_include_directive : require
#include "frame.glsl"
#include "opacity.glsl"
#include "motion.glsl"

// The fused prepass must discard cutouts before committing a depth write.
layout(set=1,binding=0) uniform sampler2D albedo;
layout(location=0) in vec2 texCoord;
layout(location=1) in float vertexOpacity;
layout(location=2) flat in uint flags;
layout(location=3) in vec4 previousClip;
layout(location=4) flat in uvec2 correspondence;

void main() {
    if(gl_FragCoord.z>=1.) discard;
    if((flags&96u)!=0u && materialOpacity(flags,texture(albedo,texCoord).a*vertexOpacity)<=0.)
        discard;
    writeMotion(previousClip,correspondence,-log2(max(gl_FragCoord.w,1e-20)));
}
