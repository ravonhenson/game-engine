// Shared by camera fragments and world-space probe hits.
float rangeWeight(float d2,float range) {
    if(range<=0.) return 1.;
    float t=d2/(range*range);
    return clamp(1.-t*t,0.,1.);
}

float spotWeight(vec3 direction,vec4 cone,float inner) {
    float cosine=dot(-direction,cone.xyz);
    float edge=clamp((cosine-cone.w)/max(inner-cone.w,1e-7),0.,1.);
    return edge*edge;
}

// Return the incident direction and a scalar weight for the source intensity.
// Range falloff goes to zero at the same sphere used by the assignment pass.
float lightWeight(uint i,vec3 position,out vec3 direction) {
    vec4 source=pointLights[2u*i];
    vec3 offset=source.xyz-position;
    float d2=dot(offset,offset);
    float weight=rangeWeight(d2,source.w);
    if (weight<=0. || d2==0.) return 0.;
    direction=offset*inversesqrt(d2);
    vec4 shape=lightShape(i);
    if (i>=uint(intensity.w)) {
        weight*=spotWeight(direction,lightCone(i),shape.x);
    }
    return weight/max(d2+shape.y,.0001);
}
