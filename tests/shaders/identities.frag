#version 450
#extension GL_GOOGLE_include_directive : require
#include "surface.glsl"

// Deliberately independent of material shading, light order and instance indices.
void main() {
    uint code = sceneIds.x + frameInfo.y + 2u * frameInfo.z;
    for (uint i=0u; i<uint(intensity.w); ++i)
        if (pointLights[2u*i].x > 0.) code += pointLightId(i);
    uvec3 ids = uvec3(code, sceneIds.yz);
    pixel = vec4(vec3(ids%32u + 1u)/32., 1.);
}
