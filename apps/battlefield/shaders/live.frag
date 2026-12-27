#version 450
#extension GL_GOOGLE_include_directive : require
#include "resolve.glsl"
#include "../../sandbox/shaders/toon_resolve.glsl"

// 4 x 6 bitmap glyphs, one hex digit per row. Keep the overlay independent
// of fonts, textures and window-system widgets so PNG captures include it.
const uint A=0x699f99u,B=0xe9e99eu,C=0x788887u,D=0xe9999eu,E=0xf8e88fu,
 F=0xf8e888u,G=0x788b97u,H=0x99f999u,I=0xe4444eu,K=0x9acaa9u,L=0x88888fu,
 M=0x9ff999u,N=0x9ddbb9u,O=0x699996u,P=0xe99e88u,R=0xe99ea9u,S=0x78861eu,
 T=0xf22222u,U=0x999996u,V=0x999966u,W=0x999ff9u,Y=0x996222u;
const uint digits[10]=uint[](0x699996u,0x262227u,0x69168fu,0xe1611eu,0x99f111u,
                            0xf8e11eu,0x68e996u,0xf12244u,0x696996u,0x699716u);
bool glyph(ivec2 p,uint bits) {
    if(p.x<0||p.x>=4||p.y<0||p.y>=6) return false;
    return ((bits>>(23-4*p.y-p.x)) & 1u)!=0u;
}
bool word(ivec2 p,uvec4 letters) {
    if(p.x<0||p.x>=20)return false;
    return glyph(ivec2(p.x%5,p.y),letters[p.x/5]);
}
bool number(ivec2 p,int n) {
    if(p.x<0||p.x>=30)return false;
    int column=5-p.x/5;
    for(int i=0;i<column;i++)n/=10;
    return (n!=0||column==0)&&glyph(ivec2(p.x%5,p.y),digits[n%10]);
}

const vec3 mint=vec3(.14,.95,.74), gold=vec3(1.,.67,.13), pink=vec3(1.,.18,.55);
const vec3 ink=vec3(.009,.014,.028), text=vec3(.86,.90,1.);

vec3 panel(vec3 col,vec2 pos,int flags) {
    vec2 p=pos-vec2(16.);
    if(any(lessThan(p,vec2(0)))||p.x>=174.||p.y>=137.)return col;
    vec4 values=effectParams[6];
    bool hold=(flags&4)!=0;
    vec3 accent=hold?gold:mint;
    if(p.x<3.)return accent;
    col=mix(col,ink,.89);
    if(p.y<29.)col=mix(col,accent,.09);
    if(p.y>=104.&&p.y<105.)return vec3(.12,.15,.20);
    ivec2 label=ivec2(floor((p-vec2(13,9))*.5));
    if(word(label,hold?uvec4(H,O,L,D):uvec4(L,I,V,E)))return accent;
    if(word(label-ivec2(55,0),(flags&2)!=0?uvec4(K,E,Y,S):uvec4(A,U,T,O)))return text;
    ivec2 q=ivec2(floor((p-vec2(13,37))*.5));
    if(q.y>=0&&q.y<33){
        int row=q.y/9;
        q.y%=9;
        uvec4 tag=row==0?uvec4(T,I,C,K):row==1?uvec4(L,E,A,D):row==2?uvec4(N,E,T,0):uvec4(E,R,R,0);
        if(word(q,tag))return vec3(.46,.60,.72);
        if(number(q-ivec2(32,0),int(round(values[row]))))
            return row==3&&values.w>0.?pink:row==2&&values.z>=25.?gold:text;
        if(row>=2&&word(q-ivec2(65,0),row==2?uvec4(M,S,0,0):uvec4(M,M,0,0)))return text;
    }
    ivec2 mode=ivec2(floor((p-vec2(13,115))*.5));
    if(word(mode,(flags&1)!=0?uvec4(P,R,E,D):uvec4(A,U,T,H)))return (flags&1)!=0?gold:mint;
    if(word(mode-ivec2(55,0),(flags&8)!=0?uvec4(R,A,W,0):uvec4(L,E,R,P)))return text;
    return col;
}

vec3 markers(vec3 col,vec2 screen,vec2 pos) {
    vec4 points=effectParams[7];
    vec4 head=viewProjection*vec4(points.x,2.20,points.y,1.);
    vec4 base=viewProjection*vec4(points.z,.06,points.w,1.);
    if(base.w>0.05){
        vec2 d=pos-(base.xy/base.w*.5+.5)*screen;
        float ring=abs(length(d*vec2(1.,1.65))-15.);
        col=mix(col,ink,1.-smoothstep(2.,3.,ring));
        col=mix(col,mint,1.-smoothstep(1.,1.8,ring));
    }
    if(head.w>0.05){
        vec2 d=pos-(head.xy/head.w*.5+.5)*screen;
        float chevron=abs(d.x)+abs(d.y*.78);
        col=mix(col,ink,1.-smoothstep(9.,10.,chevron));
        col=mix(col,effectParams[6].w>0.?pink:gold,1.-smoothstep(6.,7.,chevron));
    }
    return col;
}
void main() {
    int flags=int(effectParams[0].y);
    vec3 col;
    if((flags&32)!=0){
        vec4 src=texelFetch(hdr,ivec2(gl_FragCoord.xy),0);
        col=toneMap(src.a==0.?environment(skyDirection(),0.):src.rgb);
    }else col=resolveToon();
    if((flags&16)!=0){
        vec2 size=vec2(textureSize(hdr,0));
        float scale=max(1.,round(size.y/540.));
        vec2 pos=gl_FragCoord.xy/scale;
        col=panel(markers(col,size/scale,pos),pos,flags);
    }
    pixel=vec4(col,1.);
}
