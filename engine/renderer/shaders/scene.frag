#version 450
#extension GL_GOOGLE_include_directive : require
#include "surface.glsl"
#include "opacity.glsl"

float smith(float nd,float a2) {
    return 2.*nd/(nd+sqrt(a2+(1.-a2)*nd*nd));
}

vec3 direct(vec3 n,vec3 v,vec3 l,vec3 diffuse,vec3 f0,float roughness) {
    float nl=max(dot(n,l),0.);
    if(nl<=0.) return vec3(0.);
    vec3 h=normalize(v+l);
    float nh=max(dot(n,h),0.),nv=max(dot(n,v),.0001);
    float a2=pow(roughness,4.);
    float d=nh*nh*(a2-1.)+1.;
    float D=a2/(PI*d*d);
    float G=smith(nv,a2)*smith(nl,a2);
    vec3 F=f0+(1.-f0)*pow(1.-clamp(dot(v,h),0.,1.),5.);
    return (1.-F)*diffuse*(nl/PI)+D*G*F/(4.*nv);
}

float rangeWeight(float d2,float range) {
    if(range<=0.) return 1.;
    float t=d2/(range*range);
    return clamp(1.-t*t,0.,1.);
}

void main() {
    vec4 texel=texture(albedo,texCoord);
    float opacity=materialOpacity(surfaceFlags,texel.a*vertexOpacity);
    vec3 base=texel.rgb*color.rgb;
    if((surfaceFlags&16u)!=0u) {
        pixel=vec4(base,opacity);
        return;
    }
    vec3 geometric=normalize(worldNormal);
    vec3 n=mappedNormal(geometric);
    vec3 v=normalize(eye.xyz-world);
    vec2 mr=texture(metalRough,texCoord).bg*surface.xy;
    float metal=clamp(mr.x,0.,1.), rough=clamp(mr.y,.06,1.);
    float ao=mix(1.,texture(occlusion,texCoord).r,surface.z);
    vec3 f0=mix(vec3(.04),base,metal);
    vec3 diffuse=base*(1.-metal);
    vec3 l=normalize(sun.xyz);
    vec3 lit=direct(n,v,l,diffuse,f0,rough)*radiance.rgb*visibility(geometric,l);
    vec3 delta=lightPosition.xyz-world;
    vec3 point=delta/max(length(delta),.001);
    float d2=dot(delta,delta);
    lit+=direct(n,v,point,diffuse,f0,rough)*intensity.rgb*rangeWeight(d2,lightPosition.w)/(1.+d2);
    for(int i=0;i<int(intensity.w);i++) {
        vec4 source=pointLights[i*2];
        vec3 offset=source.xyz-world;
        float r2=max(dot(offset,offset),.0001);
        float attenuation=rangeWeight(r2,source.w)/r2;
        if(attenuation>0.)
            lit+=direct(n,v,offset*inversesqrt(r2),diffuse,f0,rough)*pointLights[i*2+1].rgb*attenuation;
    }

    // Split-sum specular IBL with an analytic fit to the integrated BRDF.
    float nv=max(dot(n,v),0.);
    vec4 r=rough*vec4(-1.,-.0275,-.572,.022)+vec4(1.,.0425,1.04,-.04);
    float a004=min(r.x*r.x,exp2(-9.28*nv))*r.x+r.y;
    vec2 ab=vec2(-1.04,1.04)*a004+r.zw;
    vec3 spec=environment(reflect(-v,n),rough*5.)*max(f0*ab.x+ab.y,vec3(0));
    lit+=ao*((1.-f0)*diffuse*environment(n,6.)+spec);
    if((surfaceFlags&8u)!=0u) lit+=materialParams*texture(emissiveMap,texCoord).rgb;
    pixel=vec4(lit+base*color.a,opacity);
}
