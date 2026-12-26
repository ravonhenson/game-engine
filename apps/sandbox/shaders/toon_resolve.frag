#version 450
#extension GL_GOOGLE_include_directive : require
#include "resolve.glsl"

vec3 paintedSky(vec3 dir) {
    return mix(vec3(1.2,1.48,1.26),vec3(.039,.45,1.05),smoothstep(-.03,.5,dir.y));
}

// Draw only on the selected object's side of a depth break. Internal facets
// stay unmarked, and ink fades on distant ranks.
float silhouette(ivec2 p,float a) {
    if(a>=0. || effectParams[0].x<=0.) return 0.;
    int radius=int(clamp(round(effectParams[0].x),1.,4.));
    const ivec2 offsets[4]=ivec2[](ivec2(1,0),ivec2(-1,0),ivec2(0,1),ivec2(0,-1));
    float d=-a-1., ink=0.;
    for(int i=0;i<4;++i) {
        ivec2 q=clamp(p+radius*offsets[i],ivec2(0),textureSize(hdr,0)-1);
        float other=abs(texelFetch(hdr,q,0).a);
        ink=max(ink,other<=1.?1.:smoothstep(.032,.075,(other+a)/max(1.,d)));
    }
    return ink*(1.-smoothstep(10.,27.,d));
}

void main() {
    ivec2 p=ivec2(gl_FragCoord.xy);
    vec4 source=texelFetch(hdr,p,0);
    vec3 linear=source.a==0.?paintedSky(skyDirection()):source.rgb;
    pixel=vec4(mix(toneMap(linear),vec3(.018,.022,.056),.84*silhouette(p,source.a)),1.);
}
