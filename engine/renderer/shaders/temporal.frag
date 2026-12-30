#version 450
#extension GL_GOOGLE_include_directive : require
#include "frame.glsl"
#include "spatial.glsl"
layout(set=0,binding=9) uniform sampler2D vectors;
layout(set=0,binding=10) uniform usampler2D surfaces;
layout(set=0,binding=11) uniform sampler2D previousColor;
layout(set=0,binding=12) uniform usampler2D previousMetadata;
layout(set=1,binding=0) uniform sampler2D transparency;
layout(location=0) out vec4 result;
layout(location=1) out uvec2 metadata;

// Reject codes correspond to engine::TemporalRejection. Only RGB is fed back.
const float cold=-1., changed=-2., depthMismatch=-3., outside=-4., reactive=-5.;
const uint reactiveBit=0x80000000u;

vec3 toYCoCg(vec3 c) {
    return vec3(dot(c,vec3(.25,.5,.25)), .5*(c.r-c.b), .5*c.g-.25*(c.r+c.b));
}
vec3 fromYCoCg(vec3 v) { return vec3(v.x+v.y-v.z,v.x+v.z,v.x-v.y-v.z); }

// Cubic convolution (Keys, a = -0.75) keeps fine texture sharp over repeated fractional translations.
// Its two central taps are positive. Count only those toward coverage.
vec4 cubic(float f) {
    float g=1.-f;
    return vec4(-.75*f*g*g,1.+f*f*(-2.25+1.25*f),1.+g*g*(-2.25+1.25*g),-.75*g*f*f);
}

// Validate taps before interpolation. An invalid neighbor must not bleed
// across a silhouette. Log depth gives a relative tolerance at all distances.
float reproject(vec2 prior,uvec2 expected,vec2 depth,out vec3 history) {
    ivec2 size=ivec2(temporalFrame.xy);
    if(any(lessThan(prior,vec2(0))) || any(greaterThanEqual(prior,vec2(size)))) return outside;
    vec2 f=fract(prior-.5);
    ivec2 cell=ivec2(floor(prior-.5));
    vec4 wx=cubic(f.x), wy=cubic(f.y);
    vec4 sum=vec4(0.);
    float support=0., reason=changed;
    for(int y=-1;y<=2;y++) for(int x=-1;x<=2;x++) {
        float weight=wx[1+x]*wy[1+y];
        if(abs(weight)<.0001) continue;
        ivec2 q=clamp(cell+ivec2(x,y),ivec2(0),size-1);
        uvec2 meta=texelFetch(previousMetadata,q,0).xy;
        if(meta.x==0u) continue;
        int layer=meta.x==expected.x ? 0 : meta.x==expected.y ? 1 : -1;
        if(layer<0) continue;
        if(abs(uintBitsToFloat(meta.y)-depth[layer])>.032) {
            if(layer==0 && weight>0.) reason=depthMismatch;
            continue;
        }
        sum+=weight*vec4(texelFetch(previousColor,q,0).rgb,1.);
        if(x>=0 && x<=1 && y>=0 && y<=1)
            support+=(x==0 ? 1.-f.x : f.x)*(y==0 ? 1.-f.y : f.y);
    }
    if(support<.25 || sum.w<.2) return reason;
    history=clamp(sum.rgb/sum.w,0.,1.);
    return support;
}

void main() {
    vec2 size=temporalJitter.zw;
    vec2 p=gl_FragCoord.xy*(size/vec2(temporalFrame.xy))+temporalJitter.xy;
    p=clamp(p,vec2(.5),size-.5);
    ivec2 center=ivec2(p);
    uvec2 ids=texelFetch(surfaces,center,0).xy;
    vec4 v=texelFetch(vectors,center,0);
    float confidence=frameFlag(temporalResolveConfidence) ? texelFetch(scene,center,0).a : 1.;
    float layer=frameFlag(temporalTransparentLayers) ? texelFetch(transparency,center,0).r : 1.;
    confidence*=layer;
    // Reserve one metadata bit for a coherent decal. Removing it also
    // invalidates the old composite even if the underlying mesh persists.
    uint overlay=layer<1. ? 0x40000000u : 0u;
    bool invalid=(ids.x&reactiveBit)!=0u || confidence==0.;
    metadata=uvec2(invalid ? 0u : (ids.x|overlay),floatBitsToUint(v.w));
    float reject=!frameFlag(temporalHasHistory) ? cold : invalid ? reactive :
                 ids.y==0u ? changed : 0.;
    if(reject<0.) {
        result=vec4(spatialAA(p),reject);
        return;
    }

    vec3 lo=vec3(2.), hi=vec3(-2.), sum=vec3(0.), squared=vec3(0.);
    vec4 current=vec4(0.);
    // A pixel on a geometric edge can cover two different surfaces as
    // jitter changes. Remember a second correspondence only when both
    // project with the same motion and the second surface remains visible.
    uvec2 expected=uvec2(ids.y|overlay,0u);
    vec2 predicted=vec2(v.z);
    float nearest=3.24;
    vec2 velocity=v.xy;
    for(int y=-1;y<=1;y++) for(int x=-1;x<=1;x++) {
        ivec2 at=center+ivec2(x,y);
        ivec2 q=clamp(at,ivec2(0),ivec2(size)-1);
        vec2 delta=vec2(at)+.5-p;
        float r2=dot(delta,delta);
        vec3 c=toYCoCg(texelFetch(scene,q,0).rgb);
        current+=exp2(-6.5*r2)*vec4(c,1.);
        lo=min(lo,c);
        hi=max(hi,c);
        sum+=c;
        squared+=c*c;
        if(r2>=nearest) continue;
        uvec2 candidate=texelFetch(surfaces,q,0).xy;
        if(candidate.x==ids.x || candidate.y==0u || (candidate.x&reactiveBit)!=0u) continue;
        vec4 other=texelFetch(vectors,q,0);
        if(length(v.xy-other.xy)>.2) continue;
        nearest=r2;
        expected.y=candidate.y|overlay;
        predicted.y=other.z;
        // The foreground determines the silhouette's movement.
        velocity=(candidate.x!=1u && (ids.x==1u || other.w<v.w)) ? other.xy : v.xy;
    }
    vec3 history;
    float speed=length(velocity);
    vec2 prior=gl_FragCoord.xy-(speed<.008 ? vec2(0.) : velocity);
    float support=reproject(prior,expected,predicted,history);
    if(support<0.) {
        result=vec4(spatialAA(p),support);
        return;
    }

    vec3 now=current.rgb/current.a;
    vec3 mean=sum/9.;
    vec3 sigma=sqrt(max(vec3(0.),squared/9.-mean*mean));
    // Clip along the history-to-current segment in luminance/chroma space.
    // Hold subpixel detail in static areas and tighten for rapid movement.
    vec3 width=mix(2.05,1.05,smoothstep(1.,16.,speed))*sigma+vec3(.002);
    lo=min(now,max(lo,mean-width));
    hi=max(now,min(hi,mean+width));
    vec3 d=toYCoCg(history)-now;
    vec3 limit=mix(now-lo,hi-now,greaterThan(d,vec3(0.)));
    vec3 ratio=(limit+vec3(.0005))/max(abs(d),vec3(.00001));
    float clip=min(1.,min(ratio.x,min(ratio.y,ratio.z)));
    // Repeated off-grid interpolation blurs fine features. Trust history
    // most for static samples or whole-pixel shifts with no resampling.
    float fraction=length(velocity-round(velocity));
    float reuse=mix(.92,.65,smoothstep(0.,.25,fraction));
    float weight=mix(reuse,.54,smoothstep(1.,24.,speed))*mix(.55,1.,support)*clip*confidence;
    result=vec4(clamp(fromYCoCg(now+weight*d),0.,1.),weight);
}
