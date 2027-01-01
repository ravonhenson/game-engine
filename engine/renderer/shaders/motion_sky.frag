#version 450
#extension GL_GOOGLE_include_directive : require
#include "frame.glsl"
#include "motion.glsl"

layout(early_fragment_tests) in;
void main() {
    // Reconstruct an eye-relative ray from the projection rows. Avoid loss
    // of precision from subtracting large world positions on the globe.
    mat4 rows=transpose(viewProjection);
    vec3 f=rows[3].xyz;
    vec2 offset=2.*temporalJitter.xy/temporalJitter.zw;
    vec3 x=rows[0].xyz-offset.x*f, y=rows[1].xyz-offset.y*f;
    vec2 clip=2.*gl_FragCoord.xy/temporalJitter.zw-1.-offset;
    vec3 ray=f+x*(clip.x/dot(x,x))+y*(clip.y/dot(y,y));
    uint tag=frameFlag(temporalReactiveSky) ? 0x80000001u : 1u;
    writeMotion(previousViewProjection*vec4(ray,0.),uvec2(tag,1u),vec2(0.));
}
