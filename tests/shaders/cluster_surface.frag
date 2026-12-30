#version 450
#extension GL_GOOGLE_include_directive : require
#include "surface.glsl"

void main() {
    if(texCoord.x<.5) discard;
    LightList list=fragmentLights();
    if(effectParams[0].x>0.) {
        // Reveal the actual fragment's list, independently of illumination.
        pixel=vec4(float(list.count),float(frameInfo.w),0.,1.);
        return;
    }
    vec3 sum=vec3(0.);
    for(uint j=0u;j<list.count;++j) {
        uint i=nextLight(list);
        vec3 l,incoming;
        if(sampleLight(i,world,l,incoming) && pointLightId(i)!=0u)
            sum+=incoming*max(l.z,0.);
    }
    pixel=vec4(sum,1.);
}
