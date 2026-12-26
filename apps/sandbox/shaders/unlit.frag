#version 450
#extension GL_GOOGLE_include_directive : require
#include "surface.glsl"

void main() {
    vec3 base=texture(albedo,texCoord).rgb*color.rgb;
    pixel=vec4(base*(1.+color.a),1.);
}
