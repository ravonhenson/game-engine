layout(set=0,binding=0) uniform Frame {
    mat4 viewProjection;
    vec4 eye, lightPosition, intensity;
    vec4 sun;       // direction to source, environment gain
    vec4 radiance;  // sun radiance, exposure
    vec4 options;   // shadows enabled, half-width, depth range
    vec4 effectParams[8]; // application parameters shared by both fragment stages
};

const float PI=3.14159265;
vec3 lightSpace(vec3 p) {
    vec3 z=normalize(sun.xyz);
    vec3 x=normalize(cross(abs(z.y)>.99?vec3(0,0,1):vec3(0,1,0),z));
    vec3 y=cross(z,x);
    p-=vec3(0,2,0);
    return vec3(dot(p,x)/options.y,dot(p,y)/options.y,.5-dot(p,z)/options.z);
}

layout(set=0,binding=2) uniform sampler2D sky;
vec3 bandColor(vec2 uv,float band) {
    float h=textureSize(sky,0).y/7.;
    return textureLod(sky,vec2(uv.x,(band+clamp(uv.y,.5/h,1.-.5/h))/7.),0.).rgb;
}
vec3 environment(vec3 dir,float band) {
    vec2 uv=vec2(atan(dir.z,dir.x)/(2.*PI),asin(clamp(dir.y,-1.,1.))/PI)+.5;
    return mix(bandColor(uv,floor(band)),bandColor(uv,ceil(band)),fract(band))*sun.w;
}
