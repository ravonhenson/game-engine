#include "frame.glsl"
layout(location=0) in vec3 worldNormal;
layout(location=1) in vec2 texCoord;
layout(location=2) in vec4 color;
layout(location=3) in vec3 world;
layout(location=4) in vec4 worldTangent;
layout(location=5) in vec4 surface; // metallic, roughness, occlusion strength, normal scale
layout(set=0,binding=1) uniform sampler2D shadowDepth;
layout(set=1,binding=0) uniform sampler2D albedo;
layout(set=1,binding=1) uniform sampler2D normals;
layout(set=1,binding=2) uniform sampler2D metalRough;
layout(set=1,binding=3) uniform sampler2D occlusion;
layout(location=6) flat in vec3 materialParams;
layout(location=0) out vec4 pixel;

vec3 mappedNormal(vec3 n) {
    if(surface.w==0.) return n;
    vec3 t=worldTangent.xyz;
    float handed=worldTangent.w;
    if(handed==0.) {
        // UV derivatives supply a frame for assets without exported tangents.
        vec3 dx=dFdx(world),dy=dFdy(world);
        vec2 a=dFdx(texCoord),b=dFdy(texCoord);
        float det=a.x*b.y-a.y*b.x;
        t=(dx*b.y-dy*a.y)*sign(det);
        handed=sign(dot(cross(dx,dy),n)*det);
    }
    t-=n*dot(t,n);
    if(dot(t,t)<1e-18) return n;
    t=normalize(t);
    vec3 local=textureLod(normals,texCoord,0.).xyz*2.-1.;
    local.xy*=surface.w;
    return normalize(mat3(t,cross(n,t)*handed,n)*local);
}

float visibility(vec3 normal,vec3 l) {
    if(options.x==0.) return 1.;
    vec3 p=lightSpace(world+normal*.012);
    if(any(greaterThan(abs(p.xy),vec2(1)))||p.z<0.||p.z>1.) return 1.;
    float bias=.00018+.00055*(1.-max(dot(normal,l),0.));
    float lit=0.;
    vec2 texel=1./vec2(textureSize(shadowDepth,0));
    for(int x=-1;x<=1;x++) for(int y=-1;y<=1;y++)
        lit+=step(p.z-bias,textureLod(shadowDepth,p.xy*.5+.5+texel*vec2(x,y),0.).r);
    return lit/9.;
}
