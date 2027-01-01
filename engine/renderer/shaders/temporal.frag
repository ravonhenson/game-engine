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
const uint reactiveBit=0x80000000u, overlayBit=0x40000000u;

// Use RGB bounds on an input change. A box around two new colors
// in YCoCg can still include a component absent from both, leaving
// a persistent old tint on a mixed pixel once the camera settles.
vec3 filterColor(vec3 c) {
    if(frameFlag(temporalChangedShading)) return c;
    return vec3(dot(c,vec3(.25,.5,.25)), .5*(c.r-c.b), .5*c.g-.25*(c.r+c.b));
}
vec3 linearRGB(vec3 v) {
    if(frameFlag(temporalChangedShading)) return v;
    return vec3(v.x+v.y-v.z,v.x+v.z,v.x-v.y-v.z);
}

// Cubic convolution (Keys, a = -0.75) keeps fine texture sharp over repeated fractional translations.
// Its two central taps are positive. Count only those toward coverage.
vec4 cubic(float f) {
    float g=1.-f;
    return vec4(-.75*f*g*g,1.+f*f*(-2.25+1.25*f),1.+g*g*(-2.25+1.25*g),-.75*g*f*f);
}

// Bound the relative parallax of two layers along the same ray. In
// previous clip space the current camera lies at o, and a point at
// view depth z projects to infinity + k/z. With a known projected
// point u at z0, k = (o.xy - u*o.w) / (1 - o.w/z0).
vec3 coverageDepths(uint id,vec4 v) {
    if(frameFlag(temporalFixedView)) return vec3(-256.,256.,1.);
    // Keep a safety margin when the clip plane moves. Rigid motion
    // bounded on the CPU can safely retain more distant silhouettes.
    bool slowDepth=frameFlag(temporalSteadyShading) && frameFlag(temporalSmallDepthChange);
    vec2 bounds=vec2(1.25*clusterDepth.x,(slowDepth ? .96 : .8)*clusterDepth.y);
    // The third component says whether a point at infinity also fits.
    float sky=1.;
    if(!frameFlag(temporalFixedEye)) {
        vec4 o=previousViewProjection*vec4(eye.xyz,1.);
        vec2 radius=.5*vec2(temporalFrame.xy);
        if(!frameFlag(temporalSteadyShading)) {
            // Keep the conservative quarter-pixel bound against the sky
            // for changing lighting, live probes and application shaders.
            float shift=length(o.xy*radius)+length(radius)*abs(o.w);
            bounds.x=max(bounds.x,shift/.25);
            return vec3(log2(bounds),sky);
        }
        vec2 projected=gl_FragCoord.xy-v.xy-radius;
        float inv=id==1u ? 0.:exp2(-v.z);
        float shift=length(o.xy*radius-projected*o.w);
        float radiusZ=.75*abs(1.-o.w*inv)/max(shift,1.e-7);
        sky=inv<=radiusZ ? 1.:0.;
        bounds.x=max(bounds.x,1./max(inv+radiusZ,1.e-7));
        bounds.y=min(bounds.y,1./max(inv-radiusZ,1.e-7));
    }
    return vec3(log2(bounds),sky);
}

bool canShareCoverage(uint id,float z,vec3 range) {
    return id==1u ? range.z!=0. : z>=range.x && z<=range.y;
}

// Validate each tap separately, including the previous layer's own depth.
float reproject(vec2 prior,uvec2 expected,vec2 depth,bool share,vec3 range,
                out vec3 history,out bool mixed) {
    mixed=false;
    ivec2 size=ivec2(temporalFrame.xy);
    if(any(lessThan(prior,vec2(0))) || any(greaterThanEqual(prior,vec2(size)))) return outside;
    vec2 f=fract(prior-.5);
    ivec2 cell=ivec2(floor(prior-.5));
    vec4 wx=cubic(f.x), wy=cubic(f.y);
    vec4 sum=vec4(0.);
    // Filter sample positions in perceptual space so that a bright
    // subpixel reflection cannot drive a dark cubic lobe below black.
    // Blending the reconstruction with the current frame stays linear.
    bool steady=frameFlag(temporalSteadyShading);
    // With one fixed eye, every rigid layer on a ray follows the same
    // reprojection. Keep the overlay tag for subsequent translations.
    bool sharedRay=steady && frameFlag(temporalFixedEye);
    float support=0., reason=changed;
    for(int y=-1;y<=2;y++) for(int x=-1;x<=2;x++) {
        float weight=wx[1+x]*wy[1+y];
        if(abs(weight)<.0001) continue;
        ivec2 q=clamp(cell+ivec2(x,y),ivec2(0),size-1);
        uvec2 meta=texelFetch(previousMetadata,q,0).xy;
        if(meta.x==0u) continue;
        float z=uintBitsToFloat(meta.y);
        bool central=x>=0 && x<=1 && y>=0 && y<=1;
        if(share && (sharedRay || (meta.x&overlayBit)==0u) &&
           canShareCoverage(meta.x&~overlayBit,z,range)) {
            // A silhouette may cross any of the four central taps during a turn.
            if(sharedRay ? central : all(equal(q,ivec2(prior))))
                mixed=mixed || meta.x!=expected.x || abs(z-depth.x)>.032;
        } else {
            // A single draw can contribute two different depths.
            bool first=meta.x==expected.x, second=meta.x==expected.y;
            if(!first && !second) continue;
            if(!(first && abs(z-depth.x)<=.032) &&
               !(second && abs(z-depth.y)<=.032)) {
                if(first && weight>0.) reason=depthMismatch;
                continue;
            }
        }
        vec3 c=texelFetch(previousColor,q,0).rgb;
        sum+=weight*vec4(steady ? sqrt(c) : c,1.);
        if(central)
            support+=(x==0 ? 1.-f.x : f.x)*(y==0 ? 1.-f.y : f.y);
    }
    if(support<.25 || sum.w<.2) return reason;
    history=clamp(sum.rgb/sum.w,0.,1.);
    if(steady) history*=history;
    return support;
}

void main() {
    // TemporalView::reference. Integrate the actual shaded subpixel samples
    // at this pose without reprojection, clipping or presentation sharpening.
    if(temporalFrame.z==4u) {
        uint count=temporalFrame.w>>16u;
        ivec2 q=ivec2(gl_FragCoord.xy);
        vec3 c=texelFetch(scene,q,0).rgb;
        if(count>1u) c=mix(texelFetch(previousColor,q,0).rgb,c,1./float(count));
        result=vec4(c,0.);
        metadata=uvec2(0u);
        return;
    }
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
    uint overlay=layer<1. ? overlayBit : 0u;
    bool invalid=(ids.x&reactiveBit)!=0u || confidence==0.;
    metadata=uvec2(invalid ? 0u : (ids.x|overlay),floatBitsToUint(v.w));
    float reject=!frameFlag(temporalHasHistory) ? cold : invalid ? reactive :
                 ids.y==0u ? changed : 0.;
    // Only a verified static composite can accumulate glass through a
    // zero-trust pixel. Keep its metadata invalid for any future motion.
    uint age=temporalFrame.w>>16u;
    if(reject<0. && !(age!=0u && layer==0.)) {
        result=vec4(spatialAA(p),reject);
        return;
    }

    // Only the built-in, fully unchanged view can converge. The jitter
    // repeats every eight samples. Preserve the integrated color after
    // three cycles while still writing the current correspondence above.
    if(age>=24u) {
        result=vec4(texelFetch(previousColor,ivec2(gl_FragCoord.xy),0).rgb,1.);
        return;
    }

    vec3 lo=vec3(2.), hi=vec3(-2.), sum=vec3(0.), squared=vec3(0.);
    vec4 current=vec4(0.),wide=vec4(0.);
    // A pixel on a geometric edge can cover two different surfaces as
    // jitter changes. For a verified rigid scene, follow the nearer
    // silhouette and validate both depths instead of following a wall
    // behind a thin slat. Dynamic content must also agree in motion.
    uvec2 expected=uvec2(ids.y|overlay,0u);
    uvec2 silhouette=metadata;
    vec2 predicted=vec2(v.z);
    float nearest=3.24,disparity=0.;
    bool stable=frameFlag(temporalSteadyShading) && (overlay==0u || frameFlag(temporalFixedEye));
    bool rigid=frameFlag(temporalRigidScene) &&
               (!frameFlag(temporalTransparentLayers) || stable);
    vec3 range=rigid ? coverageDepths(expected.x,v) : vec3(0.);
    bool share=rigid && canShareCoverage(ids.y,v.z,range) &&
               canShareCoverage(ids.x,v.w,range);
    bool eyeFixed=rigid && frameFlag(temporalFixedEye);
    bool still=rigid && frameFlag(temporalFixedView);
    vec2 velocity=still ? vec2(0.) : v.xy;
    for(int y=-1;y<=1;y++) for(int x=-1;x<=1;x++) {
        ivec2 at=center+ivec2(x,y);
        ivec2 q=clamp(at,ivec2(0),ivec2(size)-1);
        vec2 delta=vec2(at)+.5-p;
        float r2=dot(delta,delta);
        vec3 c=filterColor(texelFetch(scene,q,0).rgb);
        float gaussian=exp2(-6.5*r2);
        current+=gaussian*vec4(c,1.);
        wide+=sqrt(gaussian)*vec4(c,1.);
        lo=min(lo,c);
        hi=max(hi,c);
        sum+=c;
        squared+=c*c;
        if((eyeFixed && share) || r2>=(stable ? 3.24 : nearest)) continue;
        uvec2 candidate=texelFetch(surfaces,q,0).xy;
        if(candidate.y==0u || (candidate.x&reactiveBit)!=0u) continue;
        if(!stable && candidate.x==ids.x) continue;
        vec4 other=texelFetch(vectors,q,0);
        float difference=length(v.xy-other.xy);
        disparity=max(disparity,difference);
        if(r2>=nearest || (!stable && difference>.2)) continue;
        // One mesh can contain distinct layers (a row of chair backs).
        if(candidate.x==ids.x && (!share || abs(other.w-v.w)<.032)) continue;
        nearest=r2;
        expected.y=candidate.y|overlay;
        predicted.y=other.z;
        // The foreground determines the silhouette's movement.
        bool front=candidate.x!=1u && (ids.x==1u || other.w<v.w);
        velocity=front ? other.xy : v.xy;
        silhouette=front ? uvec2(candidate.x,floatBitsToUint(other.w)) : metadata;
    }
    vec3 now=current.rgb/current.a;
    if(age!=0u) {
        // A sample can miss an entire thin feature. In a verified static
        // view, clipping its history to this sample drops real coverage.
        vec3 prior=texelFetch(previousColor,ivec2(gl_FragCoord.xy),0).rgb;
        // Ramp in for one jitter cycle and out for the last. Each of
        // the eight phases then contributes 16 of the 128 sample units.
        // A prior weight of 28 limits every single update to 1/8.
        float n=float(age), left=24.-n;
        float sampleWeight=min(8.,min(n,left));
        float total=n<8. ? .5*n*(n+1.) :
                    n<16. ? 8.*n-28. : 128.-.5*left*(left-1.);
        float weight=1.-sampleWeight/(28.+total);
        // Temper isolated highlights using the wider reconstruction.
        now=mix(now,wide.rgb/wide.a,.25);
        result=vec4(mix(clamp(linearRGB(now),0.,1.),prior,weight),weight);
        return;
    }

    // Separated silhouettes move at different speeds. Reduce the
    // contribution of old samples and broaden the current footprint.
    float separation=stable && !eyeFixed ? smoothstep(1.2,2.8,disparity) : 0.;
    now=mix(now,wide.rgb/wide.a,.5*separation);
    // Keep the measured silhouette velocity. If that layer is close, use
    // the original two-surface test even when the center sample is distant.
    if(expected.y!=0u && !canShareCoverage(expected.y,predicted.y,range)) {
        share=false;
        // Tag the blend with the layer it follows. Otherwise a bright
        // edge can travel with the wall behind it on the next frame.
        if(stable) metadata=silhouette;
    }
    vec3 history;
    bool mixed;
    float speed=length(velocity);
    vec2 prior=gl_FragCoord.xy-(speed<.008 ? vec2(0.) : velocity);
    float support=reproject(prior,expected,predicted,share,range,history,mixed);
    if(support<0.) {
        vec3 c;
        // Resolve a newly exposed edge from current samples alone. A
        // wider footprint reduces single-sample highlights at silhouettes.
        if(stable && !eyeFixed && (support==changed || support==depthMismatch)) {
            c=clamp(linearRGB(wide.rgb/wide.a),0.,1.);
        } else c=spatialAA(p);
        result=vec4(c,support);
        return;
    }

    vec3 mean=sum/9.;
    vec3 sigma=sqrt(max(vec3(0.),squared/9.-mean*mean));
    // Clip along the history-to-current segment in the selected color space.
    // Hold subpixel detail in static areas and tighten for rapid movement.
    vec3 width=mix(2.05,1.05,smoothstep(1.,16.,speed))*sigma+vec3(.002);
    lo=min(now,max(lo,mean-width));
    hi=max(now,min(hi,mean+width));
    vec3 d=filterColor(history)-now;
    vec3 limit=mix(now-lo,hi-now,greaterThan(d,vec3(0.)));
    vec3 ratio=(limit+vec3(.0005))/max(abs(d),vec3(.00001));
    float clip=min(1.,min(ratio.x,min(ratio.y,ratio.z)));
    // A twig may be narrower than one jitter step. Don't clamp accumulated
    // coverage all the way back to sky when this sample missed the twig.
    // Respect the new color bounds after an edit.
    if(mixed && !frameFlag(temporalChangedShading)) clip=max(clip,still ? 1. : .64);
    float resampling=smoothstep(0.,.25,length(velocity-round(velocity)));
    float reuse,fast=.54;
    if(stable && (share || expected.y!=0u)) {
        if(eyeFixed) {
            // Preserve thin silhouettes. On a single surface, tighten the
            // color bounds as a turn resamples more than half a pixel.
            float turn=mixed ? 0. : smoothstep(.5,2.,speed);
            clip=max(clip,mix(.955,.8,turn));
            reuse=mix(.92,mix(.84,.78,turn),resampling);
            fast=.63;
        } else {
            // Only protect a silhouette while both layers are present.
            // An exposed wall must clip the old edge on the first step.
            float edge=smoothstep(.5,2.,disparity);
            if(expected.y!=0u) clip=max(clip,mix(.93,.6,edge));
            reuse=mix(mix(.89,.78,resampling),.63,edge);
        }
    } else {
        reuse=mix(still ? .95 : .92,share ? .72 : .65,resampling);
        if(share && !eyeFixed && (mixed || expected.y!=0u)) reuse=.72;
    }
    float weight=mix(reuse,fast,smoothstep(1.,24.,speed))*mix(.55,1.,support)*clip*confidence;
    weight*=1.-.5*separation;
    result=vec4(clamp(linearRGB(now+weight*d),0.,1.),weight);
}
