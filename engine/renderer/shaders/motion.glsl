layout(location=0) out vec4 motion;
layout(location=1) out uvec2 tags;

void writeMotion(vec4 previousClip,uvec2 ids,float depth) {
    tags=ids;
    motion=vec4(0,0,depth,depth);
    if(ids.y==0u || !frameFlag(temporalHasHistory) || previousClip.w<=1e-6 ||
       any(isnan(previousClip)) || any(isinf(previousClip))) {
        tags.y=0u;
        return;
    }
    vec2 current=(gl_FragCoord.xy-temporalJitter.xy)/temporalJitter.zw;
    vec2 prior=.5*(previousClip.xy/previousClip.w+1.);
    motion.xy=clamp((current-prior)*vec2(temporalFrame.xy),vec2(-65000.),vec2(65000.));
    if(ids.x!=1u) motion.z=log2(previousClip.w);
}
