#version 450
#extension GL_GOOGLE_include_directive : require
#include "surface.glsl"

// Pack tone, ink, layer and signed depth for the matching fullscreen pass.
void main() {
    vec3 base=texture(albedo,texCoord).rgb*color.rgb;
    vec3 n=normalize(worldNormal), l=normalize(sun.xyz);
    float light=max(dot(n,l),0.)*step(.5,visibility(n,l));
    float value=max(max(base.r,base.g),base.b);
    float tone=.45*sqrt(value)+.46*light+.09*n.y;
    float ink=0.;
    if(materialParams.y>0. && base.r>.93 && base.g>.35 && base.b<.1) ink=3.;
    else if(base.r>base.g*2. && base.r>base.b*1.3) ink=base.g>.28?0.:1.;
    else if(base.b>base.r*1.6 && base.g>base.r*1.4) ink=2.;
    else if(base.g>base.r*1.6) ink=4.;
    if(materialParams.y>0. && ink==3.) tone=.95;
    pixel=vec4(tone,ink,materialParams.y,(1.+1./gl_FragCoord.w)*(materialParams.x>0.?-1.:1.));
}
