#version 450
#extension GL_GOOGLE_include_directive : require
#include "resolve.glsl"

// Work in print swatches, then convert to linear for the sRGB attachment.
const vec3 blackInk=vec3(.055,.042,.078), stock=vec3(1.,.964,.845);
const vec3 pink=vec3(1.,.045,.35), cyan=vec3(.085,.85,.91), lemon=vec3(1.,.85,.065);

float hashPaper(vec2 p) {
    vec3 v=fract(p.xyx*vec3(.1031,.103,.0973));
    v+=dot(v,v.yzx+33.33);
    return fract((v.x+v.y)*v.z);
}
vec4 press(vec2 p) {
    return texelFetch(hdr,clamp(ivec2(p),ivec2(0),textureSize(hdr,0)-1),0);
}
float dots(vec2 p,float radius) {
    float d=length(fract(p)-.5);
    return 1.-smoothstep(radius-.055,radius+.055,d);
}

// Column fragments printed on a torn strip of recycled paper.
vec3 clipping(vec2 p) {
    vec2 cell=floor(p/vec2(3,6));
    bool glyph=mod(p.x,71.)<64. && mod(p.y,6.)<4. && hashPaper(cell)>.22;
    float density=glyph?step(.41,hashPaper(floor(p))):0.;
    return mix(stock*.93,blackInk,.56*density);
}
vec3 printZine(vec2 pixelPos) {
    vec2 extent=vec2(textureSize(hdr,0));
    float scale=extent.y/720.;
    vec2 p=pixelPos/scale;
    float grain=hashPaper(floor(pixelPos));
    float tear=hashPaper(floor(p/5.))-.5;
    float fibers=hashPaper(floor(p/vec2(13.,2.)))-.5;
    vec2 pos=pixelPos+scale*vec2(tear+grain-.5,fibers)*1.32;
    vec4 data=press(pos);
    float value=data.r, ink=data.g, layer=data.b;
    bool cut=data.a<0., sky=data.a==0.;
    float tick=layer>0.?floor(effectParams[0].y*(4.+mod(layer,5.))):0.;
    float seed=hashPaper(vec2(tick,layer+ink*.37));
    vec2 uv=mat2(.89,.46,-.46,.89)*p;
    vec2 screen=(uv+floor(seed*5.)*step(.5,layer)*vec2(1.,-2.))/(layer>0.?7.:5.);
    float dirt=grain*.052+tear*.042-.026;
    vec3 paper=stock;
    if(sky) {
        vec2 ray=p-vec2(extent.x/scale*.68,355.);
        float angle=atan(ray.y,ray.x);
        float band=fract(5.7*angle+.05*tear);
        paper=band<.43?pink:vec3(1.,.34,.37);
        paper=mix(paper,blackInk,.35*dots(uv/5.,.26));
        if(p.y+.24*p.x<138.+tear*9.+grain*4.) paper=clipping(p+vec2(0,.24*p.x));
    } else {
        // Two spot plates and an occasional yellow overprint.
        vec3 spot=ink==1.?pink:ink==2.?cyan:ink==3.?lemon:ink==4.?vec3(.77,.89,.18):stock;
        if(layer>0. && ink!=0. && seed>.79) spot=ink==1.?lemon:ink==2.?pink:cyan;
        if(!cut && ink==4.) spot=stock*.81;
        if(!cut && ink==2.) spot=vec3(.64,.68,.72);
        if(!cut && ink==1. && value<.5) spot=stock*.79;
        float level=value+dirt;
        if(layer>0. && ink!=0.) level+=.14;
        float coverage=level<.235?1.:level<.34?.59:level<.46?.31:level<.57?.14:0.;
        float marks=coverage==1.?1.:coverage==0.?0.:dots(screen,sqrt(coverage/PI));
        paper=mix(spot,blackInk,marks);
        if(!cut) paper=mix(paper,stock,.23);
        // Change paper stock and screen pattern on separate strips of a cutout.
        if(layer>0.) {
            float strip=mod(uv.y+floor(seed*3.)*18.+tear*4.,113.);
            if(ink==0. && level>.41 && strip<28.) paper=clipping(uv);
            if(ink!=0. && strip<32.) paper=mix(paper,blackInk,.68*dots(screen,.31));
            if(level<.235 && strip<16. && mod(layer,5.)==1.)
                paper=mix(blackInk,clipping(uv),.48);
        }
    }

    // An uneven inside pen stroke and a wider scissor margin behind near silhouettes.
    if(effectParams[0].x>0.) {
        float width=scale*effectParams[0].x*(1.+.55*tear+.34*fibers);
        const vec2 dir[8]=vec2[](vec2(1,0),vec2(-1,0),vec2(0,1),vec2(0,-1),
            vec2(.707,.707),vec2(-.707,.707),vec2(.707,-.707),vec2(-.707,-.707));
        bool pen=false, margin=false;
        for(int i=0;i<8;i++) {
            vec4 n=press(pos+dir[i]*width*(layer>0.?1.12:.67));
            float gap=abs(n.a)-abs(data.a);
            pen=pen || (!sky && (n.a==0. || gap>.056*abs(data.a) ||
                 (layer>0. && (n.b!=layer || n.g!=ink))));
            float a=press(pos+dir[i]*width*4.3).a;
            margin=margin || (a<0. && (sky || !cut || -a<abs(data.a)*.88));
        }
        vec4 shifted=press(pos+scale*vec2(4.+floor(seed*3.),-2.));
        if(shifted.g!=ink && (shifted.g==1. || shifted.g==2.))
            paper=mix(paper,shifted.g==1.?pink:cyan,.7);
        if(pen) paper=blackInk;
        float drop=press(pos-scale*vec2(9.,10.)).a;
        if(drop<0. && (!cut || -drop<abs(data.a)*.87)) paper=blackInk;
        if(margin) paper=stock;
    }
    float speck=grain+.12*tear+.07*fibers;
    if(speck>1.027) paper=mix(paper,stock,.67);
    if(speck<-.023) paper*=.36;
    return pow(clamp(paper+vec3(dirt*1.5+fibers*.057),0.,1.),vec3(2.2));
}

void main() {
    pixel=vec4(printZine(gl_FragCoord.xy),1.);
}
