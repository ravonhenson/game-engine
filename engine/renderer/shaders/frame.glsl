layout(set=0,binding=0) uniform Frame {
    mat4 viewProjection;
    vec4 eye, lightPosition, intensity;
    vec4 sun;       // direction to source, environment gain
    vec4 radiance;  // sun radiance, exposure
    vec4 options;   // shadows enabled, half-width, depth range, atlas tile size (0 for single)
    vec4 effectParams[8]; // application parameters shared by both fragment stages
    vec4 pointLights[32]; // position/range, RGB intensity. Count in intensity.w
    vec4 shadowCenter;
    uvec4 frameInfo; // history valid, primary light ID, sun ID, reserved
    uvec4 pointIds[4];
};

uint pointLightId(uint i) { return pointIds[i/4u][i%4u]; }

const float PI=3.14159265;
vec3 lightSpace(vec3 p) {
    vec3 z=normalize(sun.xyz);
    vec3 x=normalize(cross(abs(z.y)>.99?vec3(0,0,1):vec3(0,1,0),z));
    vec3 y=cross(z,x);
    p-=shadowCenter.xyz;
    return vec3(dot(p,x)/options.y,dot(p,y)/options.y,.5-dot(p,z)/options.z);
}

// Keep tile scales, offset and light axes in sync with vulkan/shadow_tile.h.
// The outer split covers the original world bounds. Keep its full depth range
// for all three tiles so distant buildings can still shadow nearby receivers.
float splitScale(uint split) {
    return split == 0u ? .2 : split == 1u ? .5 : 1.;
}
vec3 splitSpace(vec3 p, uint split) {
    if (split == 2u || options.w == 0.) return p;
    vec3 forward=vec3(viewProjection[0].w,viewProjection[1].w,viewProjection[2].w);
    float scale=splitScale(split);
    vec2 center=lightSpace(eye.xyz+forward*(.4*scale*options.y)).xy;
    float pitch=2.*scale/options.w;
    p.xy=(p.xy-round(center/pitch)*pitch)/scale;
    return p;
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
