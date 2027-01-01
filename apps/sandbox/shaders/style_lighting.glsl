#include "probes.glsl"
#include "opacity.glsl"

vec3 styleBase() {
    vec4 texel=texture(albedo,texCoord);
    materialOpacity(surfaceFlags,texel.a*vertexOpacity);
    return texel.rgb*color.rgb;
}

bool hasGlow() { return (surfaceFlags&8u)!=0u; }
vec3 styleEmission(vec3 base) {
    vec3 glow=hasGlow() ? materialParams*texture(emissiveMap,texCoord).rgb : vec3(0);
    return glow+base*color.a;
}

// The app keeps its palette and bands. Source selection, range and spot
// attenuation are identical to the engine's clustered PBR surface.
vec3 styleLocals(vec3 n,vec3 plane) {
    vec3 result=vec3(0);
    LightList list=fragmentLights();
    for(uint i=0u;i<list.count;++i) {
        vec3 wi,incident;
        if(sampleLight(nextLight(list),world,plane,wi,incident)) {
            float ndl=dot(n,wi);
            float band=.34*smoothstep(.06,.12,ndl)+.32*smoothstep(.37,.45,ndl)
                       +.34*smoothstep(.72,.8,ndl);
            result+=incident*(band/PI);
        }
    }
    return result;
}

vec3 styleIndirect(ProbeResult p) {
    return probeTotal(p)*(1.-clamp(surface.x,0.,1.));
}
