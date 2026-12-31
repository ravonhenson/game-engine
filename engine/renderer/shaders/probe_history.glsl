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

// A two-cell halo reaches nearby receivers even when the moved light or
// edited surface lies between centers. See ProbeChanges::limits.
vec2 historyCaps(uint probe) {
    vec2 caps=probeCaps.xy;
    if(probeInfo.w==0u) return caps;
    vec3 center=nominalCenter(probe);
    float pad=2.*params.spacing;
    for(uint i=0u;i<probeInfo.w;++i) {
        ProbeRegion r=probeRegions[i];
        vec3 gap=max(vec3(0),max(r.lowLight.xyz-center,center-r.highDistance.xyz));
        if(all(lessThanEqual(gap,vec3(pad))))
            caps=min(caps,vec2(r.lowLight.w,r.highDistance.w));
        else if(r.lowLight.w<=1.) {
            float reach=pad+length(r.highDistance.xyz-r.lowLight.xyz);
            if(dot(gap,gap)<=reach*reach) caps.x=min(caps.x,1.);
        }
    }
    return caps;
}
