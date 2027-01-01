#version 450
#extension GL_GOOGLE_include_directive : require
#include "surface.glsl"
#include "style_lighting.glsl"

// Screen derivatives give one geometric normal per triangle, even on smooth meshes.
vec3 toonShade(vec3 base,float depth) {
    vec3 face=cross(dFdx(world),dFdy(world));
    vec3 n=normalize(dot(face,worldNormal)<0. ? -face : face);
    vec3 v=normalize(eye.xyz-world);
    vec3 l=normalize(sun.xyz);
    float ndl=max(dot(n,l),0.);
    float shadow=visibility(n,l);
    bool hasSun=any(greaterThan(radiance.rgb,vec3(0)));
    float value=hasSun ? ndl*smoothstep(.18,.82,shadow) : 0.;
    vec3 shade=effectParams[2].rgb;
    float w=max(.001,effectParams[0].z);
    for(int i=1;i<4;++i) {
        float edge=effectParams[i+2].a;
        shade=mix(shade,effectParams[i+2].rgb,smoothstep(edge-w,edge+w,value));
    }
    ProbeResult probes=sampleProbes(world,n,n);
    vec3 fill=probes.weight<0. ? shade*mix(vec3(sun.w),radiance.rgb*.25,value)
                              : shade*radiance.rgb*(.25*value)+styleIndirect(probes);
    vec3 lit=base*(fill+styleLocals(n,n))+styleEmission(base);
    vec3 delta=lightPosition.xyz-world;
    vec3 wi=delta/max(length(delta),.001);
    float local=max(dot(n,wi),0.);
    float d2=dot(delta,delta);
    lit+=base*intensity.rgb*smoothstep(.25,.35,local)*rangeWeight(d2,lightPosition.w)
        /max(.0001,shadowCenter.w+d2)*localVisibility(world,n,wi,primarySource.xy);

    float metal=surface.x;
    float highlight=max(dot(n,(l+v)/max(.0001,length(l+v))),0.);
    float threshold=mix(.987,.86,surface.y);
    float glint=hasSun ? smoothstep(threshold-.015,threshold+.015,highlight) : 0.;
    lit+=mix(vec3(1.),base,.5)*glint*shadow*mix(.04,1.35,metal);
    float rim=1.-smoothstep(.16,.32,abs(dot(n,v)));
    if(hasSun) lit+=vec3(1.,.83,.52)*effectParams[0].w*rim*smoothstep(-.1,.55,dot(n,l));
    float distanceFog=max(0.,depth-5.)*effectParams[1].w;
    return mix(lit,effectParams[1].rgb,1.-exp(-distanceFog*distanceFog));
}

void main() {
    vec3 base=styleBase();
    // Alpha carries signed view depth. Zero is sky and one is ordinary color.
    float depth=1./gl_FragCoord.w;
    pixel=vec4(toonShade(base,depth),(1.+depth)*(!hasGlow() && materialParams.x>0.?-1.:1.));
}
