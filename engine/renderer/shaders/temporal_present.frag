#version 450
#extension GL_GOOGLE_include_directive : require
#include "frame.glsl"
layout(set=0,binding=9) uniform sampler2D vectors;
layout(set=0,binding=13) uniform sampler2D filtered;
layout(location=0) out vec4 pixel;

// Recover some local contrast after resampling, only in the displayed image.
// Feedback stays unsharpened so ringing cannot grow over multiple frames.
vec3 sharpen(ivec2 p,vec4 center) {
    ivec2 last=ivec2(temporalFrame.xy)-1;
    vec3 lo=center.rgb, hi=center.rgb, sum=vec3(0.);
    const ivec2 offsets[]=ivec2[](ivec2(0,1),ivec2(0,-1),ivec2(1,0),ivec2(-1,0));
    for(int i=0;i<4;i++) {
        vec3 c=texelFetch(filtered,clamp(p+offsets[i],ivec2(0),last),0).rgb;
        lo=min(lo,c);
        hi=max(hi,c);
        sum+=c;
    }
    float scale=temporalJitter.w/float(temporalFrame.y);
    float amount=mix(.45,.25,scale)*smoothstep(.1,.55,center.a);
    vec3 delta=amount*(center.rgb-.25*sum);
    vec3 limit=min(.12*(hi-lo),vec3(.035));
    return clamp(center.rgb+clamp(delta,-limit,limit),lo,hi);
}

void main() {
    vec4 c=texelFetch(filtered,ivec2(gl_FragCoord.xy),0);
    uint mode=temporalFrame.z;
    if(mode==0u && c.a>0.) c.rgb=sharpen(ivec2(gl_FragCoord.xy),c);
    else if(mode==1u) {
        vec2 p=gl_FragCoord.xy*(temporalJitter.zw/vec2(temporalFrame.xy))+temporalJitter.xy;
        ivec2 q=ivec2(clamp(p,vec2(.5),temporalJitter.zw-.5));
        vec2 v=texelFetch(vectors,q,0).xy;
        // Neutral gray is stationary. Red increases rightward, green downward.
        c.rgb=vec3(.22)+vec3(v/(8.+length(v)),0.)*.65;
    } else if(mode==2u) {
        const vec3 palette[]=vec3[](vec3(.015,.16,.06),vec3(.18,.22,.28),
            vec3(1.,.18,.02),vec3(1.,.02,.52),vec3(.05,.35,1.),vec3(.95,.72,.02));
        c.rgb=palette[clamp(int(-c.a),0,5)];
    } else if(mode==3u) c.rgb=vec3(max(c.a,0.));
    pixel=vec4(c.rgb,1.);
}
