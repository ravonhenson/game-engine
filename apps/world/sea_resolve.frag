#version 450
#extension GL_GOOGLE_include_directive : require
#include "resolve.glsl"
void main() {
    vec4 src=texelFetch(hdr,ivec2(gl_FragCoord.xy),0);
    vec3 dir=skyDirection();
    vec3 horizon=mix(vec3(.64,1.08,1.14),vec3(.12,.48,1.),smoothstep(0.,.45,dir.y));
    vec3 sea=vec3(.009,.13,.275);
    vec3 sky=mix(sea,horizon,smoothstep(-.25,.025,dir.y));
    pixel=vec4(toneMap(src.a==0.?sky:src.rgb),1.);
}
