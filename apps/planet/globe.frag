#version 450
#extension GL_GOOGLE_include_directive : require
#include "surface.glsl"

// Normals carry a plain color and UVs the slope. The planet is centered on the origin and
// effectParams[0..2] hold the columns of its rotation.
vec3 toPlanet(vec3 v) {
    return vec3(dot(effectParams[0].xyz,v),dot(effectParams[1].xyz,v),dot(effectParams[2].xyz,v));
}
vec3 toWorld(vec3 v) {
    return effectParams[0].xyz*v.x+effectParams[1].xyz*v.y+effectParams[2].xyz*v.z;
}

void main() {
    float relief=effectParams[1].w;
    vec3 base=toPlanet(worldNormal);
    vec3 up=normalize(world);
    vec3 p=toPlanet(up);
    vec3 east=normalize(vec3(p.z,0.,-p.x)+vec3(1e-6,0.,0.));
    vec3 n=normalize(toWorld(p-relief*(texCoord.x*east+texCoord.y*cross(p,east))));
    float light=dot(n,normalize(sun.xyz));
    float day=smoothstep(-.12,.1,dot(up,normalize(sun.xyz)));
    float shade=.72+.14*smoothstep(.1,.14,light)+.1*smoothstep(.38,.42,light)
        +.08*smoothstep(.76,.8,light);
    pixel=vec4(base*shade*mix(.55,1.,day),1.);
}
