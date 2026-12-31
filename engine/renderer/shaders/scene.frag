#version 450
#extension GL_GOOGLE_include_directive : require
#include "surface.glsl"
#include "opacity.glsl"
#define PROBE_REFLECTION
#include "probes.glsl"

// Same order as LightingView in engine/scene.h.
const uint beautyView=0u, directView=1u, diffuseSkyView=2u, diffuseBounceView=3u,
           diffuseEmittersView=4u, specularView=5u, probeCoverageView=6u, probeLevelsView=7u,
           reflectedSkyView=8u;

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

void main() {
    vec4 texel=texture(albedo,texCoord);
    // Depth EQUAL must not turn a tie with the far clear value into coverage.
    if(gl_FragCoord.z>=1.) discard;
    float opacity=materialOpacity(surfaceFlags,texel.a*vertexOpacity);
    vec3 base=texel.rgb*color.rgb;
    if((surfaceFlags&16u)!=0u) {
        pixel=vec4(probeGrid.w<=directView ? base : vec3(0),opacity);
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
    lit+=direct(n,v,point,diffuse,f0,rough)*intensity.rgb*rangeWeight(d2,lightPosition.w)
         /max(shadowCenter.w+d2,.0001);
    LightList list=fragmentLights();
    for(uint i=0u;i<list.count;++i) {
        uint j=nextLight(list);
        vec3 direction;
        float attenuation=lightWeight(j,world,direction);
        if(attenuation>0.)
            lit+=direct(n,v,direction,diffuse,f0,rough)*pointLights[2u*j+1u].rgb*attenuation;
    }

    // Split-sum specular IBL with an analytic fit to the integrated BRDF.
    float nv=max(dot(n,v),0.);
    vec4 r=rough*vec4(-1.,-.0275,-.572,.022)+vec4(1.,.0425,1.04,-.04);
    float a004=min(r.x*r.x,exp2(-9.28*nv))*r.x+r.y;
    vec2 ab=vec2(-1.04,1.04)*a004+r.zw;
    vec3 reflected=reflect(-v,n);
    vec3 response=max(f0*ab.x+ab.y,vec3(0));
    vec3 spec=environment(reflected,rough*5.)*response;
    // The dominant direction shifts toward the normal as the lobe widens.
    vec3 lobe=mix(reflected,n,rough*rough);
    if(dot(lobe,lobe)<1.e-8) lobe=n;
    ProbeResult probes=sampleRelativeProbes(world,vec3(0),n,geometric,lobe);
    bool covered=probes.weight>=0.;
    if(!covered) probes.sky=environment(n,6.);
    else spec*=clamp(probes.skyVisibility,0.,1.);
    vec3 skySpec=spec;
    // Broad reflections can use the probe's cosine-filtered surface radiance.
    // Exclude the sky (already sampled above) and fade out before the GGX
    // lobe is sharp enough to require directional scene detail.
    if(covered) spec+=response*(probes.bounce+probes.emitters)*smoothstep(.45,.9,rough);
    // Probe transport already includes geometric sky and surface visibility.
    // Keep baked AO on the prefiltered environment fallback and specular IBL.
    vec3 receiver=(1.-f0)*diffuse;
    vec3 indirectReceiver=covered ? receiver : ao*receiver;
    uint view=probeGrid.w;
    if(view==beautyView || view==directView) {
        if(view==beautyView) lit+=covered ? receiver*probeTotal(probes)+ao*spec
                                         : ao*(receiver*probes.sky+spec);
        if((surfaceFlags&8u)!=0u) lit+=materialParams*texture(emissiveMap,texCoord).rgb;
        lit+=base*color.a;
    } else if(view==diffuseSkyView) lit=indirectReceiver*probes.sky;
    else if(view==diffuseBounceView) lit=indirectReceiver*probes.bounce;
    else if(view==diffuseEmittersView) lit=indirectReceiver*probes.emitters;
    else if(view==specularView) lit=ao*spec;
    else if(view==reflectedSkyView) lit=ao*skySpec;
    else if(view==probeCoverageView)
        lit=vec3(float(covered),float(probes.weight>0.),clamp(probes.weight,0.,1.));
    else if(view==probeLevelsView) lit=probes.levelColor;
    pixel=vec4(lit,opacity);
}
