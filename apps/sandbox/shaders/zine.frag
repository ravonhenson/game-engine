#version 450
#extension GL_GOOGLE_include_directive : require
#include "surface.glsl"
#include "style_lighting.glsl"

// Pack tone, ink, layer and signed depth for the matching fullscreen pass.
void main() {
    vec3 plane=receiverPlane(world,normalize(worldNormal));
    vec3 base=styleBase();
    vec2 printParams=hasGlow()?vec2(0):materialParams.xy;
    vec3 n=normalize(worldNormal), l=normalize(sun.xyz);
    bool hasSun=any(greaterThan(radiance.rgb,vec3(0)));
    float light=hasSun ? max(dot(n,l),0.)*step(.5,visibility(n,l)) : 0.;
    float value=max(max(base.r,base.g),base.b);
    ProbeResult probes=sampleProbes(world,n,n);
    vec3 indirect=probes.weight<0. ? vec3(sun.w) : styleIndirect(probes);
    vec3 locals=styleLocals(n,plane);
    bool primary=any(greaterThan(intensity.rgb,vec3(0)));
    if(primary) {
        vec3 delta=lightPosition.xyz-world;
        vec3 wi=delta/max(length(delta),.001);
        float d2=dot(delta,delta);
        locals+=intensity.rgb*rangeWeight(d2,lightPosition.w)*max(dot(n,wi),0.)
               /max(.0001,shadowCenter.w+d2)*localVisibility(world,plane,wi,primarySource.xy)/PI;
    }
    float energy=dot(indirect+locals,vec3(.2126,.7152,.0722));
    float paper=probes.weight<0. && frameInfo.w==0u && !primary && hasSun ? .45 : .12+.33*sqrt(max(energy,0.));
    float tone=paper*sqrt(value)+.46*light+.09*n.y;
    float glow=dot(styleEmission(base),vec3(.2126,.7152,.0722));
    tone=mix(tone,1.,1.-exp(-glow));
    float ink=0.;
    if(printParams.y>0. && base.r>.93 && base.g>.35 && base.b<.1) ink=3.;
    else if(base.r>base.g*2. && base.r>base.b*1.3) ink=base.g>.28?0.:1.;
    else if(base.b>base.r*1.6 && base.g>base.r*1.4) ink=2.;
    else if(base.g>base.r*1.6) ink=4.;
    if(printParams.y>0. && ink==3.) tone=.95;
    pixel=vec4(tone,ink,printParams.y,(1.+1./gl_FragCoord.w)*(printParams.x>0.?-1.:1.));
}
