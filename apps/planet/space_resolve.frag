#version 450
#extension GL_GOOGLE_include_directive : require
#include "resolve.glsl"

float hash(vec3 p) {
    p=fract(p*vec3(.1031,.1030,.0973));
    p+=dot(p,p.yxz+33.33);
    return fract((p.x+p.y)*p.z);
}
void main() {
    vec4 source=texelFetch(hdr,ivec2(gl_FragCoord.xy),0);
    if(source.a!=0.) {
        pixel=vec4(toneMap(source.rgb),1.);
        return;
    }
    vec3 dir=skyDirection();
    vec3 cell=floor(dir*190.);
    float star=step(.9985,hash(cell))*smoothstep(.45,.1,length(fract(dir*190.)-.5));
    vec3 color=vec3(.004,.006,.018)+star*vec3(.75,.85,1.)*hash(cell+7.);
    // Two stepped bands of glow where the view ray skims the planet.
    float along=-dot(eye.xyz,dir);
    vec3 nearest=eye.xyz+dir*along;
    float height=length(nearest)/effectParams[3].x-1.;
    if(along>0. && height<.05) {
        float day=smoothstep(-.5,.4,dot(normalize(nearest),normalize(sun.xyz)));
        float glow=height<.018 ? .85 : .28;
        color=mix(color,vec3(.12,.5,.95),glow*mix(.15,1.,day)*effectParams[3].y);
    }
    pixel=vec4(toneMap(color),1.);
}
