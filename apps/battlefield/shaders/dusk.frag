#version 450
#extension GL_GOOGLE_include_directive : require
#include "surface.glsl"
#include "probes.glsl"

// Project the joints on each dominant wall axis. Fade the mortar as soon as
// it becomes subpixel, including when flying up to the overview.
float stonework(vec3 n) {
    vec2 p = vec2(abs(n.z)>abs(n.x) ? world.x : world.z,world.y) / vec2(1.07,.46);
    vec2 width = max(fwidth(p),vec2(.0001));
    p.x += .5*mod(floor(p.y),2.);
    vec2 cell = floor(p);
    vec2 d = .5-abs(fract(p)-.5);
    vec2 gap = 1.-smoothstep(vec2(0.),width+vec2(.017,.036),d);
    float value = fract(sin(dot(cell,vec2(43.71,72.13)))*516.32);
    float block = .88+.24*value-.34*max(gap.x,gap.y);
    return mix(block,1.,max(smoothstep(.03,.15,max(width.x,width.y)),abs(n.y)));
}

// The masonry and infantry meshes already have flat normals. Give the upward
// and downward faces different sky fill, even inside the wall's shadow.
vec3 sunset(vec3 base, vec3 n, vec3 view) {
    vec3 l = normalize(sun.xyz);
    float facing = dot(n,l);
    float exposed = smoothstep(.22,.8,visibility(n,l));
    float day = smoothstep(.06,.15,facing)*exposed;
    float up = smoothstep(-.26,.76,n.y);
    vec3 shade = mix(vec3(.066,.113,.29),vec3(.43,.51,.74),up);
    shade += vec3(.077,.056,.074)*smoothstep(-.55,-.12,facing);
    // Replace the painted sky fill where a live volume supplies indirect
    // light. Keep the directional bands and armor highlights authored here.
    ProbeResult indirect = sampleProbes(world,n,n);
    if (indirect.weight>=0.) shade = probeTotal(indirect);
    vec3 key = radiance.rgb*(.18+.17*smoothstep(.38,.49,facing));
    vec3 lit = base*mix(shade,key,day) + vec3(.007,.005,.019);

    bool soldier = materialParams.y > 0.;
    if (soldier) {
        // Keep the two companies distinct in the backlight. A glancing
        // highlight on the plates follows the actual view and light vectors.
        vec3 faction = materialParams.y < 1.5 ? vec3(1.,.19,.054) : vec3(.02,.69,.93);
        float plate = smoothstep(.10,.43,min(base.r,base.b));
        lit = mix(lit,lit*vec3(.55,.63,.72)+faction*.055,plate*(1.-day));
        float glint = smoothstep(.932,.97,dot(n,normalize(l+view+vec3(.0001))));
        lit += vec3(1.9,1.02,.37)*glint*plate*exposed;
        lit *= mix(.47,1.,smoothstep(.06,1.32,world.y));
    } else if (texCoord.x > .5) {
        lit = vec3(3.6,1.16,.16);
    } else if (texCoord.x < -.5) {
        lit *= stonework(n);
    }

    // Mirror the four sconces. A brief pulse lights passing armor as well
    // as the stone. World-space falloff stays anchored when the camera moves.
    vec3 b = effectParams[6].xyz;
    vec3 delta = vec3(sign(world.x)*b.x,b.y+.27,sign(world.z)*b.z)-world;
    float d2 = dot(delta,delta);
    float flicker = 1.+.11*sin(13.*effectParams[0].y+sign(world.x)*2.);
    float glow = (.4+.6*max(dot(n,delta)*inversesqrt(d2+.01),0.))/(.56+d2*d2);
    lit += vec3(2.6,.51,.057)*glow*flicker*(.25+base);
    float edge = 1.-smoothstep(.06,.34,abs(dot(n,view)));
    lit += vec3(1.2,.49,.13)*edge*smoothstep(-.20,.25,facing)*exposed;
    return lit;
}

void main() {
    vec3 view = normalize(eye.xyz-world);
    vec3 lit = sunset(texture(albedo,texCoord).rgb*color.rgb,normalize(worldNormal),view);
    if (materialParams.z > .5) {
        float h = (world.y-effectParams[6].y);
        lit = mix(vec3(9.,3.2,.31),vec3(3.,.37,.02),smoothstep(.09,.52,h));
    }
    if (materialParams.z < -.5)
        lit = materialParams.z < -1.5 ? vec3(.58,.31,.18) : vec3(6.,2.7,.42);
    // Horizontal haze keeps the overhead profiling camera clear. The lower
    // layers of the distant landscape pick up more dust than the spires.
    float distanceXZ = length(world.xz-eye.xz);
    float height = smoothstep(1.,20.,world.y);
    float mist = 1.-exp(-max(0.,distanceXZ-9.)*mix(.012,.0038,height));
    vec3 haze = mix(vec3(.52,.21,.14),vec3(.28,.12,.20),height);
    float towardSun = pow(max(dot(-view,normalize(sun.xyz)),0.),14.);
    haze += vec3(.31,.105,.03)*towardSun;
    lit = mix(lit,haze,mist);
    // Same signed view depth as the sandbox ink pass.
    pixel = vec4(lit,(1.+1./gl_FragCoord.w)*(materialParams.x>0. ? -1. : 1.));
}
