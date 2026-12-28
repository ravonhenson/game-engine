#version 450
#extension GL_GOOGLE_include_directive : require
#include "surface.glsl"

float hash(vec2 p) {
    vec3 a=fract(vec3(p.xyx)*vec3(.1031,.103,.0973));
    a+=dot(a,a.yzx+33.33);
    return fract((a.x+a.y)*a.z);
}

void main() {
    vec3 face=normalize(cross(dFdx(world),dFdy(world)));
    vec3 n=dot(face,worldNormal)<0. ? -face : face;
    vec3 l=normalize(sun.xyz);
    float direct=clamp(dot(n,l),0.,1.)*visibility(n,l);
    float water=effectParams[6].x;
    float time=effectParams[6].y;
    float h=world.y-water;
    vec3 base=color.rgb;
    if(materialParams.y==1.) {
        // Height bands follow the waterline. Expose stone on steep slopes.
        float slope=1.-n.y;
        base=mix(vec3(.36,.66,.13),vec3(.055,.34,.135),smoothstep(.4,4.6,h));
        base=mix(base,vec3(.27,.255,.23),smoothstep(.15,.36,slope));
        base=mix(base,vec3(.48,.55,.54),smoothstep(3.8,5.6,h));
        base=mix(base,vec3(.91,1.,1.14),smoothstep(5.,5.25,h-slope*2.));
        if(h<.42) base=vec3(1.05,.724,.35);
        if(h<.18) base=vec3(.82,.49,.215);
        if(h<.07+.024*sin(4.*world.x+1.7*world.z+time*2.)) base=vec3(1.45,1.8,1.75);
    }
    if(materialParams.y==2.) {
        vec2 p=world.xz;
        float depth=smoothstep(12.,29.,length(p)+1.4*sin(.6*p.x+.24*p.y));
        vec3 sea=mix(vec3(.024,.57,.64),vec3(.009,.13,.275),depth);
        vec2 wave=p*vec2(.6,2.8)+vec2(time*.33,0);
        float ripple=hash(floor(wave));
        sea*=.95+.1*ripple;
        if(ripple>.96 && abs(fract(wave.y)-.5)<.07 && abs(fract(wave.x)-.5)<.26)
            sea+=vec3(.27,.52,.54);
        vec3 dir=normalize(world-eye.xyz);
        vec3 haze=mix(vec3(.009,.13,.275),vec3(.64,1.08,1.14),smoothstep(-.25,.025,dir.y));
        pixel=vec4(mix(sea*mix(.65,1.,visibility(vec3(0,1,0),l)),haze,smoothstep(50.,85.,length(world-eye.xyz))),1.);
        return;
    }
    vec3 light=mix(vec3(.37,.47,.66),vec3(1.08,1.,.82),direct);
    light+=vec3(.13,.11,.08)*step(.64,direct);
    pixel=vec4(base*(light+color.a),1.);
}
