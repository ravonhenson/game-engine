// The fragment pass reads the current descriptor. Probe hit lighting supplies
// a read-only address for the preceding update, remapped to the current lattice.
#ifndef PROBE_SOURCE
#include "probe_data.glsl"
layout(std430,set=0,binding=14) readonly buffer DiffuseProbes { ProbeData probeData[]; };
#define PROBE_SOURCE probeData
#endif

struct ProbeResult {
    vec3 sky;
    vec3 bounce;
    vec3 emitters;
    float weight; // -1 outside, zero inside with no visible probes
    vec3 levelColor;
    float skyVisibility;
};
vec3 probeTotal(ProbeResult p) { return p.sky+p.bounce+p.emitters; }

// Fold across adjacent octahedral edges, including at the south pole.
int probeTexel(ivec2 xy,int side) {
    if(xy.x<0 || xy.x>=side) xy=ivec2(clamp(xy.x,0,side-1),side-1-xy.y);
    if(xy.y<0 || xy.y>=side) xy=ivec2(side-1-xy.x,clamp(xy.y,0,side-1));
    return xy.x+xy.y*side;
}

struct ProbeFilter { ivec4 texels; vec4 factors; };
ProbeFilter probeFilter(vec3 d,int side) {
    vec2 uv=d.xy/dot(abs(d),vec3(1));
    if(d.z<0.) uv=(1.-abs(uv.yx))*mix(vec2(-1.),vec2(1.),greaterThanEqual(uv,vec2(0)));
    uv=(uv*.5+.5)*float(side)-.5;
    ivec2 t=ivec2(floor(uv));
    vec2 f=fract(uv);
    return ProbeFilter(ivec4(probeTexel(t,side),probeTexel(t+ivec2(1,0),side),
                             probeTexel(t+ivec2(0,1),side),probeTexel(t+ivec2(1),side)),
                       vec4(1.-f.x,f.x,1.-f.x,f.x)*vec4(1.-f.y,1.-f.y,f.y,f.y));
}

float probeVisibility(uint i,vec3 delta,float range) {
    if(range<=1.e-10) return 1.;
    ProbeFilter f=probeFilter(delta,12);
    vec2 m=vec2(0);
    for(int k=0;k<4;++k) m+=f.factors[k]*PROBE_SOURCE[i].distanceMoments[f.texels[k]];
    if(range<=m.x) return 1.;
    float variance=max(0.,m.y-m.x*m.x), gap=range-m.x;
    float p=variance/(variance+gap*gap);
    return p*p*p;
}

ProbeResult sampleLevel(uint level,float spacing,vec3 p,vec3 normal,vec3 geometric,vec3 reflection) {
    ProbeResult result=ProbeResult(vec3(0),vec3(0),vec3(0),0.,vec3(0),0.);
    vec3 q=p+geometric*.12;
    // At a snap both trilinear stencils must use the same world cells.
    // Ease off the outgoing column without moving the visibility query.
    vec3 shift=probeLevels[level].border.xyz;
    vec3 cursor=clamp(q,max(vec3(0),shift),vec3(probeGrid.xyz)-1.+min(vec3(0),shift));
    uvec3 base=uvec3(clamp(cursor,vec3(0),vec3(probeGrid.xyz)-2.));
    vec3 t=clamp(cursor-vec3(base),0.,1.);
    ProbeFilter f=probeFilter(normal,6);
#ifdef PROBE_REFLECTION
    ProbeFilter spec=probeFilter(reflection,6);
#endif
    for(uint i=0u;i<8u;++i) {
        uvec3 bits=(uvec3(i)>>uvec3(0,1,2))&1u;
        vec3 tri=mix(1.-t,t,vec3(bits));
        float w=tri.x*tri.y*tri.z;
        if(w<=0.) continue;
        uvec3 cell=base+bits;
        uint index=level*probeInfo.y+cell.x+probeGrid.x*(cell.y+probeGrid.y*cell.z);
#ifdef PROBE_HISTORY
        uint j=priorProbe(level,cell);
        if(j==missingProbe) continue;
#else
        uint j=index;
#endif
        ProbePlacement location=PROBE_SOURCE[j].placement;
        if(location.state==PROBE_INACTIVE) continue;
#ifdef PROBE_HISTORY
        // A changed neighbor cannot feed back light from its former position.
        if((params.flags&1u)!=0u && !samePlacement(location,placementOf(index))) continue;
#endif
        vec3 center=vec3(cell)+location.offset;
        vec3 delta=q-center;
        float len=length(delta);
        float vis=probeVisibility(j,delta,len*spacing);
        if(vis<.1) continue;
        // Signed receiver-plane distance keeps a flat wall's weights stable.
        float side=dot(center-p,geometric);
        float front=clamp((side+.05)/.3,0.,1.);
        w*=vis*(.005+.995*front*front*(3.-2.*front));
        for(int k=0;k<4;++k) {
            ProbeLight l=PROBE_SOURCE[j].light[f.texels[k]];
            float s=w*f.factors[k];
            result.sky+=l.sky.rgb*s;
            result.bounce+=l.bounce.rgb*s;
            result.emitters+=l.emitters.rgb*s;
#ifdef PROBE_REFLECTION
            // Reuse the visible corners and their geometric weights. Only
            // the direction changes for the environment reflection.
            float blocked=PROBE_SOURCE[j].light[spec.texels[k]].emitters.w;
            result.skyVisibility+=(1.-blocked)*spec.factors[k]*w;
#endif
        }
        result.weight+=w;
    }
    if(result.weight>0.) {
        result.sky/=result.weight;
        result.bounce/=result.weight;
        result.emitters/=result.weight;
        result.skyVisibility/=result.weight;
    }
    return result;
}

ProbeResult sampleRelativeProbes(vec3 origin,vec3 delta,vec3 normal,vec3 geometric,vec3 reflection) {
    ProbeResult result=ProbeResult(vec3(0),vec3(0),vec3(0),-1.,vec3(0),0.);
    if(probeGrid.x==0u) return result;
    vec2 lengths=vec2(dot(normal,normal),dot(geometric,geometric));
    if(!all(greaterThan(lengths,vec2(1.e-20))) || any(isinf(lengths))) return result;
    uint shortest=min(min(probeGrid.x,probeGrid.y),probeGrid.z);
    float width=min(2.,probeFocus.w>0. ? .5*(float(shortest/2u)-.5) : .25*float(shortest));
    float remaining=1.;
    for(uint level=0u;level<probeInfo.x && remaining>0.;++level) {
        vec4 grid=probeLevels[level].originSpacing;
        // Subtract the exact lattice origin before adding the small ray
        // displacement. Avoid subtracting two separately rounded centers.
        precise vec3 local=probeInfo.x>1u || probeFocus.w>0.
                           ? fma(-grid.xyz,vec3(grid.w),origin) : origin-grid.xyz;
        precise vec3 p=(local+delta)/grid.w;
        // Reject invalid interpolants before converting coordinates to storage indices.
        if(!all(greaterThanEqual(p,vec3(-.5))) ||
           !all(lessThanEqual(p,vec3(probeGrid.xyz)-.5))) continue;
        vec3 margin=min(p+.5,vec3(probeGrid.xyz)-.5-p);
#ifdef PROBE_HISTORY
        // A missing level has no evidence. A blocked level, in contrast,
        // still has a measured zero and must not reveal the next cascade.
        ivec4 shift=probeLevels[level].shift;
        if(shift.w<0) continue;
        vec3 old=p+vec3(shift.xyz);
        margin=min(margin,min(old+.5,vec3(probeGrid.xyz)-.5-old));
        if(any(lessThan(margin,vec3(0)))) continue;
#endif
        if(probeFocus.w>0. && level+1u<probeInfo.x) {
            precise vec3 offset=abs(((origin-probeFocus.xyz)+delta)/grid.w);
            margin=min(margin,vec3(probeGrid.xyz/2u)-.5-offset);
            if(any(lessThanEqual(margin,vec3(0)))) continue;
        }
        result.weight=max(0.,result.weight);
        float edge=min(margin.x,min(margin.y,margin.z));
        float share=remaining*(level+1u==probeInfo.x ? 1. : smoothstep(0.,width,edge));
        if(share<=0.) continue;
        ProbeResult l=sampleLevel(level,grid.w,p,normal,geometric,reflection);
        result.sky+=l.sky*share;
        result.bounce+=l.bounce*share;
        result.emitters+=l.emitters*share;
        result.weight+=l.weight*share;
        result.skyVisibility+=l.skyVisibility*share;
        if(probeGrid.w==7u) {
            const vec3 colors[6]=vec3[6](vec3(.025,.68,.36),vec3(.025,.25,.93),
                 vec3(.95,.33,.035),vec3(.64,.06,.39),vec3(.38,.18,.83),vec3(.94,.76,.13));
            result.levelColor+=colors[level]*share;
        }
        remaining-=share;
    }
    return result;
}
ProbeResult sampleRelativeProbes(vec3 origin,vec3 delta,vec3 normal,vec3 geometric) {
    return sampleRelativeProbes(origin,delta,normal,geometric,normal);
}
ProbeResult sampleProbes(vec3 position,vec3 normal,vec3 geometric) {
    return sampleRelativeProbes(position,vec3(0),normal,geometric);
}
#undef PROBE_SOURCE
