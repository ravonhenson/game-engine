#version 450
#extension GL_GOOGLE_include_directive : require
#include "resolve.glsl"
#include "clouds.glsl"

// The sky from any height, in a local tangent frame. effectParams[0].w
// goes from 0 on the ground to 1 in space, [1].w is the planet's radius and [2].w the altitude.
float hash(vec3 p) {
    p=fract(p*vec3(.1031,.1030,.0973));
    p+=dot(p,p.yxz+33.33);
    return fract((p.x+p.y)*p.z);
}
vec3 toPlanet(vec3 v) {
    return vec3(dot(effectParams[0].xyz,v),dot(effectParams[1].xyz,v),dot(effectParams[2].xyz,v));
}
vec3 localUp() {
    if(effectParams[4].w==0.) return vec3(0.,1.,0.);
    return normalize(mat3(effectParams[0].xyz,effectParams[1].xyz,effectParams[2].xyz)*effectParams[4].xyz);
}
void marchClouds(inout vec4 layer,vec3 origin,vec3 dir,vec3 sunDir,float start,float end) {
    if(end<=start || layer.a>.985) return;
    float span=end-start;
    float close=1.-smoothstep(.07,.65,start);
    // Clip only the last step as the ray length changes. Redistributing all
    // samples at each integer count would cause bands around the horizon.
    float stride=clamp(1./mix(180.,680.,close),span/36.,span/4.);
    int count=int(ceil(span/stride));
    for(int i=0;i<count;i++) {
        float stepSize=min(stride,span-float(i)*stride);
        float t=start+float(i)*stride+.5*stepSize;
        vec3 point=origin+t*dir;
        float r=length(point);
        float h=clamp((r-base)/(top-base),0.,1.);
        vec3 axis=point/r;

        float fine=(1.-smoothstep(2.,4.,t))*(1.-smoothstep(.002,.012,stepSize));
        float local=close*(1.-smoothstep(.06,.24,t));
        CloudSample cloud;
        float density=sampleCloud(point,axis,h,fine,local,cloud);
        if(density<=0.) continue;

        float mu=dot(axis,sunDir);
        vec3 towardSun=sunDir-axis*mu;
        towardSun.xz=cloud.turn*towardSun.xz;
        float neighbor=cloudDensity(cloud.p+towardSun*vec3(.07,.12,.07),fine);
        float crown=smoothstep(.12,.85,h+1.7*(cloud.field-neighbor)-.25*cloud.eddy);
        vec3 tint=mix(vec3(.217,.28,.39),vec3(1.52,1.37,1.11),mix(crown,smoothstep(.36,.70,crown),.5));
        tint*=mix(vec3(.09,.13,.26),vec3(1.),smoothstep(-.16,.65,mu));
        float haze=(1.-effectParams[0].w)*smoothstep(.045,.38,t);
        tint=mix(tint,vec3(.49,.55,.41),haze);
        float alpha=(1.-layer.a)*(1.-exp(-stepSize*205.*density*density));
        layer+=vec4(tint,1.)*alpha;
        if(layer.a>.985) break;
    }
}

vec3 clouds(vec3 color,vec3 dir,vec3 light,float distanceToCenter,float limit) {
    vec3 origin=toPlanet(localUp()*distanceToCenter);
    vec3 ray=toPlanet(dir), sunDir=toPlanet(light);
    float along=-dot(origin,ray);
    vec3 closest=origin+along*ray;
    float d2=dot(closest,closest);
    if(d2>=top*top) return color;
    float outer=sqrt(top*top-d2);
    float start=max(0.,along-outer), end=min(limit,along+outer);
    if(end<=start) return color;
    vec4 layer=vec4(0.);
    // Split both grazing and crossing rays at closest approach. This keeps
    // sample spacing continuous as the clear gap below the cloud base closes.
    float gap=sqrt(max(0.,base*base-d2));
    marchClouds(layer,origin,ray,sunDir,start,min(end,along-gap));
    marchClouds(layer,origin,ray,sunDir,max(start,along+gap),end);
    return layer.rgb+(1.-layer.a)*color;
}

const vec3 horizon=vec3(.493,.553,.39);
vec3 daylight(float rise) {
    vec3 air=mix(horizon,vec3(.139,.263,.357),smoothstep(0.,.40,rise));
    return mix(air,vec3(.083,.18,.308),smoothstep(.38,1.,rise)*.72);
}

vec3 skyColor(vec3 dir,vec3 l,float radius,float altitude) {
    float space=effectParams[0].w;
    float s=dot(dir,l);

    float cosine=radius/(radius+altitude), dip=sqrt(max(0.,1.-cosine*cosine));
    vec3 air=daylight(dot(dir,localUp())+dip*smoothstep(500.,4500.,altitude));
    air+=vec3(.31,.22,.10)*pow(max(0.,s),12.);
    air=mix(air,vec3(1.35,1.13,.72),smoothstep(.977,.999,s)*.38);

    // Stars stay fixed to the planet.
    vec3 far=toPlanet(dir), cell=floor(far*190.);
    float star=step(.9985,hash(cell))*smoothstep(.45,.1,length(fract(far*190.)-.5));
    vec3 color=vec3(.004,.006,.018)+star*vec3(.75,.85,1.)*hash(cell+7.);
    // Two stepped bands of glow where the view ray skims the planet.
    vec3 center=-localUp()*(radius+altitude);
    float along=dot(center,dir);
    vec3 nearest=dir*along-center;
    float height=length(nearest)/radius-1.;
    if(along>0. && height<.05) {
        float day=smoothstep(-.5,.4,dot(normalize(nearest),l));
        color=mix(color,vec3(.12,.5,.95),(height<.018 ? .85 : .28)*mix(.15,1.,day));
    }
    color=mix(air,color,space);
    color=mix(color,vec3(1.6,1.5,1.2),smoothstep(.9982,.9985,s));
    return color;
}

// Add the eye's radial position to recover height at the curved horizon,
// even after walking some distance from the tangent frame's origin.
vec3 atmosphere(vec3 color,vec3 offset,vec3 dir,vec3 light,float radius,float altitude) {
    vec3 point=offset+localUp()*(radius+altitude);
    float height=max(0.,length(point)-radius);
    vec3 up=normalize(point);
    float day=smoothstep(-.12,.1,dot(up,light));
    float space=effectParams[0].w;

    // The same distance response for ground, water, trees and added geometry.
    // Work in metres and linear color, before the filmic display curve.
    float distanceM=length(offset);
    float low=height/2500., high=max(altitude,0.)/2500., rise=high-low;
    float thick=abs(rise)<.01 ? exp(-low) : (exp(-low)-exp(-high))/rise;
    float orbitalAir=(1.-exp(-distanceM*thick/22000.))*mix(1.,.4,space);
    vec3 orbital=mix(color,vec3(.42,.68,.88)*mix(1.,mix(.25,1.,day),space),orbitalAir);

    float path=distanceM*thick;
    float fog=1.-exp(-path*.00057);
    vec3 teal=vec3(.122,.286,.253);
    vec3 farBlue=vec3(.104,.182,.281);
    vec3 air=mix(teal,farBlue,smoothstep(800.,4000.,path));
    vec3 hills=mix(color,air,fog);
    // Pool haze in valleys. Use radial height so that the far side of the
    // spherical horizon does not get treated as a low-lying valley.
    float mist=.48*fog*(1.-smoothstep(0.,340.,height));
    hills=mix(hills,horizon,mist);
    hills=mix(hills,daylight(dot(dir,localUp())),smoothstep(4600.,12500.,distanceM));
    color=mix(hills,orbital,smoothstep(1300.,6500.,altitude));

    // Fade out the atmospheric rim for objects high above the surface.
    float rim=1.-max(dot(up,-dir),0.);
    float glow=.5*space*smoothstep(.55,1.,rim)*(1.-smoothstep(4000.,12000.,height));
    return mix(color,vec3(.3,.72,1.05)*mix(.25,1.,day),glow);
}

void main() {
    vec4 source=texelFetch(hdr,ivec2(gl_FragCoord.xy),0);
    float radius=effectParams[1].w, altitude=effectParams[2].w;
    vec3 offset=sceneOffset();
    vec3 dir=normalize(offset), l=normalize(sun.xyz);
    vec3 color=source.a==0. ? skyColor(dir,l,radius,max(altitude,0.))
                            : atmosphere(source.rgb,offset,dir,l,radius,altitude);
    vec3 base=color;
    if(effectParams[5].w>0.)
        color=clouds(color,dir,l,1.+altitude/radius,length(offset)/radius);
    // The terrain reprojection cannot describe clouds drifting in front of it.
    float trust=source.a==0. ? 1. : source.a;
    if(frameFlag(temporalResolveConfidence))
        trust*=mix(1.,.4,smoothstep(.03,.3,length(color-base)));
    pixel=vec4(toneMap(color),trust);
}
