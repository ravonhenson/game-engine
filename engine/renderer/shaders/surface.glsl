#include "frame.glsl"
#include "lights.glsl"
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
layout(set=1,binding=4) uniform sampler2D emissiveMap;
layout(location=6) flat in vec3 materialParams;
layout(location=7) flat in uint surfaceFlags;
layout(location=8) in float vertexOpacity;
layout(location=9) flat in uvec3 sceneIds; // object, geometry, material (0 for anonymous)
layout(location=0) out vec4 pixel;

vec3 mappedNormal(vec3 n) {
    vec2 a=dFdx(texCoord),b=dFdy(texCoord);
    if(surface.w==0.) return n;
    vec3 t=worldTangent.xyz;
    float handed=worldTangent.w;
    if(handed==0.) {
        // UV derivatives supply a frame for assets without exported tangents.
        vec3 dx=dFdx(world),dy=dFdy(world);
        float det=a.x*b.y-a.y*b.x;
        t=(dx*b.y-dy*a.y)*sign(det);
        handed=sign(dot(cross(dx,dy),n)*det);
    }
    t-=n*dot(t,n);
    if(dot(t,t)<1e-18) return n;
    t=normalize(t);
    vec3 local=textureGrad(normals,texCoord,a,b).xyz*2.-1.;
    if((surfaceFlags&2u)!=0u) local.z=sqrt(max(0.,1.-dot(local.xy,local.xy)));
    local.xy*=surface.w;
    return normalize(mat3(t,cross(n,t)*handed,n)*local);
}

float shadowSample(vec3 p,float bias,uint split) {
    if(any(greaterThan(abs(p.xy),vec2(1)))||p.z<0.||p.z>1.) return 1.;
    float lit=0.;
    vec2 texel=1./vec2(textureSize(shadowDepth,0));
    vec2 uv=p.xy*.5+.5;
    if(options.w>0.) {
        vec2 tile=vec2(split%2u,split/2u);
        // A texel on a grazing receiver spans more depth in the outer tiles.
        // Preserve the original slope bias for the middle tile.
        bias*=max(1.,2.*splitScale(split));
        // Keep all nine filter taps within this tile, including at its edge.
        uv=(tile+clamp(uv,1.5/options.w,1.-1.5/options.w))*.5;
    }
    for(int x=-1;x<=1;x++) for(int y=-1;y<=1;y++)
        lit+=step(p.z-bias,textureLod(shadowDepth,uv+texel*vec2(x,y),0.).r);
    return lit/9.;
}

float visibility(vec3 normal,vec3 l) {
    if(options.x==0.) return 1.;
    vec3 p=lightSpace(world+normal*.012);
    float bias=.00018+.00055*(1.-max(dot(normal,l),0.));
    if(options.w==0.) return shadowSample(p,bias,0u);
    float depth=1./(gl_FragCoord.w*options.y);
    uint split=depth<.72*splitScale(0u)?0u:depth<.72*splitScale(1u)?1u:2u;
    if(split==2u) return shadowSample(p,bias,2u);
    vec3 q=splitSpace(p,split);
    float edge=max(abs(q.x),abs(q.y));
    float blend=max(smoothstep(.88,1.,edge),smoothstep(.61,.72,depth/splitScale(split)));
    float nearLit=shadowSample(q,bias,split);
    if(blend==0.) return nearLit;
    vec3 next=splitSpace(p,split+1u);
    return mix(nearLit,shadowSample(next,bias,split+1u),blend);
}
