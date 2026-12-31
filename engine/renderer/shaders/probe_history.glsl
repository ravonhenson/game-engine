// Shared by hit feedback and integration. The offset and old base are
// computed in integer lattice coordinates on the CPU, even on zoom.
const uint missingProbe=0xffffffffu;
uint priorProbe(uint level,uvec3 cell) {
    ivec4 mapping=probeLevels[level].shift;
    ivec3 c=ivec3(cell)+mapping.xyz;
    if(mapping.w<0 || any(lessThan(c,ivec3(0))) ||
       any(greaterThanEqual(c,ivec3(probeGrid.xyz)))) return missingProbe;
    return uint(mapping.w+c.x+int(probeGrid.x)*(c.y+int(probeGrid.y)*c.z));
}

// Match ProbeChanges::limits. Each response packs the source cap,
// lamp travel, blocker travel and the largest individual blocker span.
float motionCap(float travel,float cells,float samples) {
    float strength=min(1.,samples*travel/(cells*params.spacing));
    return strength*probeCaps.z<=samples ? probeCaps.z : samples/strength-1.;
}
vec3 historyCaps(uint probe) {
    vec3 caps=vec3(probeCaps.xy,probeResponse.x);
    vec2 travel=vec2(probeResponse.y,0.);
    vec3 center=nominalCenter(probe);
    float pad=2.*params.spacing;
    for(uint i=0u;i<probeInfo.w;++i) {
        ProbeRegion r=probeRegions[i];
        vec3 gap=max(vec3(0),max(r.lowLight.xyz-center,center-r.highDistance.xyz));
        if(all(lessThanEqual(gap,vec3(pad)))) {
            caps=min(caps,vec3(r.lowLight.w,r.highDistance.w,r.response.x));
            float range=max(params.spacing,max(max(gap.x,gap.y),gap.z));
            float width=r.response.w>0. ? min(1.,r.response.w/range) : 1.;
            float swept=r.response.z*width*(params.spacing/range);
            travel=max(travel,vec2(max(r.response.y,swept),r.response.z));
        } else if(r.lowLight.w<=1.) {
            float reach=pad+length(r.highDistance.xyz-r.lowLight.xyz);
            if(dot(gap,gap)<=reach*reach) caps.xz=min(caps.xz,vec2(1.,r.response.x));
        }
    }
    if(travel.x>0.) caps.x=min(caps.x,motionCap(travel.x,probeResponse.z,3.));
    if(travel.y>0.) caps.yz=min(caps.yz,vec2(motionCap(travel.y,probeResponse.w,2.)));
    return caps;
}
