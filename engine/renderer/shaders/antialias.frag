#version 450
// Spatial edge smoothing after application shading and before UI composition.
// Work in perceptual brightness for detection and linear RGB for coverage.
layout(set=0,binding=5) uniform sampler2D scene;
layout(location=0) out vec4 pixel;

vec3 sampleAt(vec2 p) {
    vec2 size=vec2(textureSize(scene,0));
    return textureLod(scene,clamp(p,vec2(.5),size-.5)/size,0.).rgb;
}
float luma(vec3 c) { return sqrt(dot(c,vec3(.2126,.7152,.0722))); }
float light(vec2 p) { return luma(sampleAt(p)); }

// Follow a step until its contrast changes, recording which side it ends on.
vec2 endpoint(vec2 p,vec2 along,float midpoint,float threshold) {
    const float steps[6]=float[](1.,2.,3.,5.,8.,12.);
    for(int i=0;i<6;++i) {
        float delta=light(p+steps[i]*along)-midpoint;
        if(abs(delta)>=threshold) return vec2(steps[i],delta);
    }
    return vec2(16.,0.);
}
void main() {
    vec2 p=gl_FragCoord.xy;
    vec2 x=vec2(1,0), y=vec2(0,1);
    vec3 base=texelFetch(scene,ivec2(p),0).rgb;
    pixel=vec4(base,1.);
    float c=luma(base), n=light(p-y), s=light(p+y), w=light(p-x), e=light(p+x);
    float high=max(c,max(max(n,s),max(w,e)));
    float low=min(c,min(min(n,s),min(w,e)));
    float contrast=high-low;
    if(contrast<max(.035,.095*high)) return;

    float nw=light(p-x-y), ne=light(p+x-y), sw=light(p-x+y), se=light(p+x+y);
    float horizontal=2.*abs(n+s-2.*c)+abs(nw+sw-2.*w)+abs(ne+se-2.*e);
    float vertical=2.*abs(w+e-2.*c)+abs(nw+ne-2.*n)+abs(sw+se-2.*s);
    bool row=horizontal>=vertical;
    vec2 across=row?y:x, along=row?x:y;
    float a=row?n:w, b=row?s:e;
    if(abs(a-c)>abs(b-c)) { across=-across; b=a; }
    float mid=.5*(c+b), limit=.25*abs(c-b);
    vec2 edge=p+.5*across;
    vec2 left=endpoint(edge,-along,mid,limit), right=endpoint(edge,along,mid,limit);
    vec2 nearEnd=left.x<right.x?left:right;
    float coverage=nearEnd.y*(c-mid)<0. ? .5-nearEnd.x/(left.x+right.x) : 0.;
    float mean=(2.*(n+s+w+e)+nw+ne+sw+se)/12.;
    float detail=smoothstep(.25,1.,abs(mean-c)/contrast);
    pixel.rgb=sampleAt(p+across*max(coverage,.4*detail*detail));
}
