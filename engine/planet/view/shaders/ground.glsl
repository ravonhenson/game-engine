// Surface materials sampled in planet coordinates.
float hash(ivec3 p,int period) {
    uvec3 q=uvec3((p%period+period)%period);
    uint h=q.x*374761393u+q.y*668265263u+q.z*2147483647u;
    h=(h^(h>>13))*1274126177u;
    return float((h^(h>>16))&0xffffu)/65535.;
}
// Smooth noise from 0 to 1 with cells this many meters wide. It repeats after 1024 m
// for power of two cells up to 128 m, and after 1024 cells for wider ones.
float noise(vec3 p,float cell) {
    int period=cell<=128. ? int(1024./cell) : 1024;
    p/=cell;
    ivec3 i=ivec3(floor(p));
    vec3 f=fract(p);
    f=f*f*(3.-2.*f);
    float v=0.;
    for(int n=0;n<8;n++) {
        ivec3 o=ivec3(n&1,n>>1&1,n>>2);
        vec3 w=mix(1.-f,f,vec3(o));
        v+=w.x*w.y*w.z*hash(i+o,period);
    }
    return v;
}
// Rises from 0 to 1 within a pixel as a value passes zero.
float edge(float x) {
    return clamp(x/max(fwidth(x),1e-6)+.5,0.,1.);
}

// Broad color groups describe the land. Keep high frequency contrast for
// occasional exposed soil and stone instead of graining every square metre.
vec3 landColor(float warm,float rain,float height,float slope,float shore,
               float large,float small,float grit,float dist) {
    float patchiness=.38*large+1.16*small+.08*grit;
    float moisture=smoothstep(30.,1000.,rain-6.*max(warm,0.)+patchiness*230.);
    float cool=1.-smoothstep(-6.,11.,warm);
    float alpine=smoothstep(830.,1420.,height+patchiness*260.);
    float bare=smoothstep(.39,.55,slope+.18*patchiness);
    float rock=max(bare,alpine);
    float lightGrass=smoothstep(-.07,.09,patchiness+.12*small);
    vec3 grass=mix(vec3(.189,.231,.041),vec3(.052,.164,.044),moisture);
    grass=mix(grass,vec3(.14,.17,.103),.68*cool);
    grass*=mix(vec3(.68,.82,1.),vec3(1.31,1.13,.84),lightGrass);
    vec3 soil=mix(vec3(.28,.15,.064),vec3(.117,.071,.041),moisture);
    float exposed=1.-smoothstep(-.35,-.15,patchiness+.095*moisture-.12*slope);
    vec3 c=mix(grass,soil,.8*exposed);
    float arid=1.-smoothstep(-95.,150.,rain-9.*max(warm,0.)+patchiness*110.);
    c=mix(c,vec3(.442,.285,.124),arid*(1.-cool));
    vec3 stone=mix(vec3(.102,.111,.115),vec3(.227,.201,.157),
                   smoothstep(-.2,.2,patchiness+.09*grit));
    c=mix(c,stone,rock);
    float beach=(1.-smoothstep(1.3,3.1,shore+small*2.8))*smoothstep(-2.,3.,warm);
    vec3 sand=mix(vec3(.29,.201,.102),vec3(.57,.432,.215),smoothstep(.02,.45,shore+.09*grit));
    c=mix(c,sand,beach*(1.-smoothstep(600.,3400.,dist)));
    float snow=(1.-smoothstep(-12.,-6.,warm+patchiness*3.))*(1.-smoothstep(.55,.86,slope));
    c=mix(c,vec3(.79,.87,.99),snow);
    return c*(1.+.16*patchiness+(.062+.105*rock)*grit);
}

