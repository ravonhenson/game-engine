// Mirrors engine/probe_volume.h and ProbeVolume::lookup. Values are irradiance
// divided by pi, before the receiver's albedo, metallic, Fresnel and occlusion.
struct ProbeLight {
    vec4 sky;
    vec4 bounce;
    vec4 emitters;
};
struct ProbeData {
    ProbeLight light[36];
    vec2 distanceMoments[144];
};
layout(std430,set=0,binding=14) readonly buffer DiffuseProbes { ProbeData probeData[]; };

struct ProbeResult {
    vec3 sky;
    vec3 bounce;
    vec3 emitters;
    float weight; // -1 outside, zero inside with no visible probes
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
    for(int k=0;k<4;++k) m+=f.factors[k]*probeData[i].distanceMoments[f.texels[k]];
    if(range<=m.x) return 1.;
    float variance=max(0.,m.y-m.x*m.x), gap=range-m.x;
    float p=variance/(variance+gap*gap);
    return p*p*p;
}

ProbeResult sampleProbes(vec3 position,vec3 normal,vec3 geometric) {
    ProbeResult result=ProbeResult(vec3(0),vec3(0),vec3(0),-1.);
    if(probeGrid.x==0u) return result;
    vec3 p=(position-probeOrigin.xyz)/probeOrigin.w;
    // Reject invalid interpolants before converting coordinates to storage indices.
    vec2 lengths=vec2(dot(normal,normal),dot(geometric,geometric));
    if(!all(greaterThanEqual(p,vec3(-.5))) || !all(lessThanEqual(p,vec3(probeGrid.xyz)-.5))
       || !all(greaterThan(lengths,vec2(1.e-20))) || any(isinf(lengths))) return result;
    result.weight=0.;
    vec3 q=p+geometric*.12;
    uvec3 base=uvec3(clamp(q,vec3(0),vec3(probeGrid.xyz)-2.));
    vec3 t=clamp(q-vec3(base),0.,1.);
    ProbeFilter f=probeFilter(normal,6);
    for(uint i=0u;i<8u;++i) {
        uvec3 bits=(uvec3(i)>>uvec3(0,1,2))&1u;
        vec3 tri=mix(1.-t,t,vec3(bits));
        float w=tri.x*tri.y*tri.z;
        if(w<=0.) continue;
        uvec3 cell=base+bits;
        uint j=cell.x+probeGrid.x*(cell.y+probeGrid.y*cell.z);
        vec3 delta=q-vec3(cell);
        float len=length(delta);
        float vis=probeVisibility(j,delta,len*probeOrigin.w);
        if(vis<.1) continue;
        // Signed receiver-plane distance keeps a flat wall's weights stable.
        float side=dot(vec3(cell)-p,geometric);
        float front=clamp((side+.05)/.3,0.,1.);
        w*=vis*(.005+.995*front*front*(3.-2.*front));
        for(int k=0;k<4;++k) {
            ProbeLight l=probeData[j].light[f.texels[k]];
            float s=w*f.factors[k];
            result.sky+=l.sky.rgb*s;
            result.bounce+=l.bounce.rgb*s;
            result.emitters+=l.emitters.rgb*s;
        }
        result.weight+=w;
    }
    if(result.weight>0.) {
        result.sky/=result.weight;
        result.bounce/=result.weight;
        result.emitters/=result.weight;
    }
    return result;
}
