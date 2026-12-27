#version 450
#extension GL_GOOGLE_include_directive : require
#include "resolve.glsl"
#include "../../sandbox/shaders/toon_resolve.glsl"

// Thin, angular banks of cloud drift along the horizon in world space.
float ridge(float x) {
    return abs(fract(x)-.5)*2.;
}
float cloud(vec2 p, float h, float drift) {
    float x = p.x + drift*effectParams[0].y;
    float top = .057*ridge(x*1.7)+.028*ridge(x*4.3)+.018*ridge(x*9.8);
    float base = p.y-h-.009*ridge(x*2.);
    return smoothstep(-.001,.002,base)*(1.-smoothstep(-.002,.001,base-top+.055));
}

vec3 sunsetSky(vec3 d) {
    vec3 sky = mix(vec3(2.7,.89,.27),vec3(1.14,.145,.115),smoothstep(.025,.29,d.y));
    sky = mix(sky,vec3(.069,.055,.22),smoothstep(.22,.51,d.y));
    vec2 p = vec2(d.x+.53*d.z,d.y);
    float clouds = cloud(p,.176,.004)+cloud(p+vec2(.32,0),.294,.006)
                   +cloud(p+vec2(.85,0),.429,.007);
    float disc = length(d-normalize(sun.xyz));
    sky += vec3(1.8,.86,.22)*exp(-8.*disc);
    sky += vec3(6.,4.6,1.75)*(1.-smoothstep(.089,.092,disc));
    return mix(sky,vec3(1.6,.49,.22),.83*clouds);
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec4 src = texelFetch(hdr,p,0);
    vec3 lit = src.a==0. ? sunsetSky(skyDirection()) : src.rgb;
    vec3 col = mix(toneMap(lit),vec3(.012,.009,.032),.80*silhouette(p,src.a));
    vec2 screen = 2.*gl_FragCoord.xy/vec2(textureSize(hdr,0))-1.;
    col *= 1.-.18*smoothstep(.42,2.,dot(screen,screen));
    pixel = vec4(col,1.);
}
