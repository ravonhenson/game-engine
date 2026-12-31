#version 450
#extension GL_GOOGLE_include_directive : require
#include "surface.glsl"
#include "probes.glsl"
#include "ground.glsl"
#include "clouds.glsl"

// Ground seen from any height. Normals carry temperature, rain and height above the nearest
// shore, and UVs the slope. Coordinates are local to a nearby tangent frame. effectParams[0..2] hold
// the planet's axes in this space, [3] the viewer's planet position mod 1024 m and [4] the whole
// position. [0].w goes from 0 on the ground to 1 in space.
vec3 toPlanet(vec3 v) {
    return vec3(dot(effectParams[0].xyz,v),dot(effectParams[1].xyz,v),dot(effectParams[2].xyz,v));
}
vec3 toWorld(vec3 v) {
    return effectParams[0].xyz*v.x+effectParams[1].xyz*v.y+effectParams[2].xyz*v.z;
}
// Detail of this size fades out before it is too small to draw.
float near(float cell,float dist) {
    return 1.-smoothstep(cell*50.,cell*160.,dist);
}
// Surface waves stay fixed in planet coordinates. Frequencies repeat after
// 1024 metres, so crossing a camera-relative coordinate wrap cannot move them.
vec3 gradientOnWater(float value) {
    vec3 dx=dFdx(world),dy=dFdy(world),n=cross(dx,dy);
    return (cross(dy,n)*dFdx(value)+cross(n,dx)*dFdy(value))/max(dot(n,n),1e-20);
}

// A shared wave front crosses the mesh seam from the shallows to wet sand.
float swash(vec3 p,float time) {
    float drift=sin(time*1.178097+4.*noise(p,8.));
    float lace=noise(p+vec3(drift*.25),1.)-.5;
    return .49+.33*drift+.49*lace+.16*(noise(p,.25)-.5);
}

vec3 waterLight(vec3 p,vec3 up,vec3 light,vec3 shade,float depth,float warm,
                float large,float small,float dist,bool river) {
    float ice=1.-smoothstep(-12.,-10.,warm+large*2.4);
    float d=max(0.,depth);
    float bottom=d*max(.4,1.+large*.55+small*.3);
    vec3 shallows=mix(vec3(.15,.545,.365),vec3(.013,.335,.34),smoothstep(.1,3.,bottom));
    vec3 water=mix(shallows,vec3(.007,.153,.27),smoothstep(1.,16.,bottom));
    water=mix(water,vec3(.007,.085,.18),smoothstep(10.,140.,bottom));
    water=mix(water,vec3(.004,.039,.115),smoothstep(110.,1050.,bottom));
    if(river) water=mix(vec3(.09,.30,.24),vec3(.014,.145,.195),smoothstep(.1,3.8,d));
    vec3 color=water*shade;
    if(dist<4000. && ice<1.) {
        float time=effectParams[3].w;
        vec3 view=(eye.xyz-world)/dist;
        vec3 normal=toWorld(up);
        float footprint=max(length(dFdx(world)),length(dFdy(world)));
        float detail=1.-smoothstep(.12,1.8,footprint);
        float mid=1.-smoothstep(1.,8.,footprint);
        float bend=noise(p,8.)-.5;
        float tau=6.2831853;
        vec3 phase=tau*(vec3(dot(p,vec3(9.,3.,-5.)),dot(p,vec3(-6.,5.,14.)),dot(p,vec3(23.,11.,-8.)))/64.
                        -vec3(21.,29.,44.)*(time/64.));
        phase+=vec3(5.,3.,-3.5)*bend+vec3(2.5,-1.6,1.8)*(noise(p,2.)-.5);
        phase.y+=noise(p+17.,4.)*4.;
        vec3 waves=sin(phase+sin(phase.yzx)*.52);
        float crossWave=sin(dot(p,vec3(1.,-2.,-1.))*tau/4.-time*tau*.5+bend*6.
                            +3.5*(noise(p+31.,2.)-.5)+.57*sin(phase.x-phase.z));
        float swell=dot(waves,vec3(.24,.26,.20))+crossWave*.30;
        // The channel's across coordinate gives the bank direction even around bends.
        // Crossfade two drifting samples so flow can turn without stretching over time.
        if(river) {
            vec3 across=toPlanet(gradientOnWater(texCoord.y));
            vec3 flow=cross(across,up)/max(length(across),1e-5);
            float t=fract(time*.25);
            float a=noise(p-flow*(t*5.),2.);
            float b=noise(p-flow*(fract(t+.5)*5.),2.);
            swell=mix(b,a,1.-abs(2.*t-1.))*2.-1.;
        }
        float chop=noise(p+vec3(waves.x,waves.z,waves.y)*.19,.5)-.5;
        float wave=swell+.36*detail*chop;
        vec3 slope=gradientOnWater(wave);
        vec3 n=normalize(normal-.105*slope/max(1.,length(slope)*.4));
        float facing=clamp(dot(view,n),0.,1.);
        float fresnel=pow(1.-facing,4.);
        vec3 reflected=reflect(-view,n);
        vec3 sky=mix(vec3(.31,.48,.46),vec3(.068,.24,.35),smoothstep(.02,.48,reflected.y));
        // Warm sand visible through the first metre of water.
        float clear=exp(-d*(river?3.5:1.55)/max(.48,dot(normal,view)));
        vec3 bed=mix(vec3(.36,.31,.155),vec3(.56,.47,.25),bend+.5);
        vec3 tint=mix(water,bed,clear*.79);
        tint*=1.+.22*mid*swell+.08*detail*chop;
        float caustic=1.-smoothstep(.02,.096,abs(swell+.35*chop-.12));
        tint+=vec3(.074,.118,.064)*caustic*detail*exp(-1.45*d)*smoothstep(.08,.32,d);
        vec3 local=mix(tint*shade,sky,(.035+.315*fresnel)*mix(1.,.65,float(river)));
        // Narrow painted crests and broken sun reflections.
        float crest=river?wave:wave+.10*crossWave;
        float ridge=smoothstep(.53,.735,crest)*smoothstep(-.04,.21,bend+chop*.57);
        ridge*=smoothstep(.06,.37,d);
        float alignment=max(0.,dot(reflected,light));
        float spark=smoothstep(.978,.999,alignment);
        local+=vec3(.32,.51,.48)*ridge*mix(detail,mid,.25)*(river?.42:1.);
        float glitter=(1.-smoothstep(.65,.97,dot(normal,view)))*(river?.28:1.);
        local+=vec3(1.,.89,.58)*(.72*spark+.052*pow(alignment,12.))*mid*glitter;
        // Depth divided by its surface gradient estimates metres to the bank.
        float shore=d/mix(.083,clamp(length(gradientOnWater(depth)),.045,.42),smoothstep(.05,.42,d));
        float lace=noise(p+waves*.18,.5)*.6+noise(p,2.)*.4;
        float surge=sin(time*(tau*12./64.)+bend*5.+shore*1.35);
        float wash=shore+(lace-.5)*1.3+.25*surge;
        float front=swash(p,time);
        float rim=(1.-smoothstep(.08,.47,wash+front*.57))*smoothstep(0.,.32,shore);
        float breaker=1.-smoothstep(.065,.24,abs(wash-1.2-.45*surge));
        float spray=smoothstep(.33,.62,lace+.19*wave);
        float foam=(rim*.72+breaker*spray*.92+spray*.26*(1.-smoothstep(.4,2.,wash)))*smoothstep(0.,.28,shore);
        foam*=detail*(1.-smoothstep(.5,2.,d))*(river?.45:1.);
        if(!river){
            // Feather the sand color across the waterline.
            local=mix(vec3(.29,.29,.177)*shade,local,smoothstep(0.,.65,shore));
            foam=max(foam,detail*(1.-smoothstep(.025,.18,shore+front))*.85);
        }
        local=mix(local,vec3(.85,1.04,.94),clamp(foam,0.,1.));
        color=mix(local,color,smoothstep(800.,4000.,dist));
    }
    return mix(color,vec3(.69,.84,.92)*shade,ice);
}

// Rounded flecks of broken stone. Project onto all three planes to keep
// steep faces and the poles free of seams. Coordinates wrap every 1024 m.
float chips(vec2 p,float footprint) {
    vec2 cell=floor(p);
    ivec3 id=ivec3(cell,3);
    float pick=hash(id,4096);
    vec2 center=.22+.56*vec2(hash(id+1,4096),hash(id+2,4096));
    vec2 d=fract(p)-center;
    d.y+=d.x*(hash(id+3,4096)-.5);
    d.x*=1.35;
    float radius=.05+.13*pick;
    float coverage=1.-smoothstep(radius-footprint,radius+footprint,length(d));
    return coverage*(.18+clamp((d.x-d.y)/radius,-.7,.7))*smoothstep(.52,.95,pick);
}

// Integrate toward the sun through the part of the deck above this surface.
// Filter out the smallest eddies to keep moving shadows soft at grazing angles.
float cloudShadow(vec3 point,vec3 light) {
    float along=dot(point,light), r2=dot(point,point);
    if(along<=0. || r2>=top*top) return 0.;
    float d2=r2-along*along;
    float start=sqrt(max(base*base,r2)-d2)-along;
    float end=sqrt(top*top-d2)-along;
    float stride=(end-start)/5.;
    float optical=0.;
    for(int i=0;i<5;i++) {
        vec3 at=point+light*(start+(float(i)+.5)*stride);
        float r=length(at);
        CloudSample cloud;
        float density=sampleCloud(at,at/r,(r-base)/(top-base),.35,0.,cloud);
        optical+=density*density;
    }
    return smoothstep(0.,.2,along)*(1.-exp(-205.*stride*optical));
}

// Retain the authored distant fill and soften the transition well inside
// the outer walking grid. A covered but fully obstructed lookup is black.
vec3 ambientLight(vec3 fallback,vec3 n,float dist) {
    if(probeGrid.x==0u || dist>=40.) return fallback;
    ProbeResult p=sampleProbes(world,n,n);
    return p.weight<0. ? fallback : mix(probeTotal(p),fallback,smoothstep(24.,40.,dist));
}

// Tree patches carry outward normals and a palette index instead of slopes.
vec3 treeColor(vec3 l,float dist) {
    vec3 n=normalize(worldNormal);
    float kind=texCoord.x;
    vec3 bark=vec3(.116,.058,.029);
    vec3 leaf=kind<1.5 ? vec3(.027,.107,.072) :
              kind<2.5 ? vec3(.082,.238,.042) :
              kind<3.5 ? vec3(.13,.214,.034) : vec3(.034,.17,.072);
    float light=dot(n,l);
    vec3 tint=kind<.5 ? bark : leaf;
    vec3 shade=mix(ambientLight(vec3(.31,.49,.65),n,dist),vec3(1.40,1.23,.71),mix(smoothstep(-.32,.92,light),smoothstep(.26,.49,light),.44));
    if(dist<145.) {
        vec3 p=toPlanet(world-eye.xyz)+effectParams[3].xyz;
        float detail=noise(p,.25)*.64+noise(p,.0625)*.36;
        if(kind<.5) {
            // Filter along the trunk without breaking the 1024 m coordinate wrap.
            vec3 up=normalize(toPlanet(world-eye.xyz)+effectParams[4].xyz);
            float grain=noise(p,.125)+noise(p+up*.09,.125)+noise(p-up*.09,.125);
            detail=mix(detail,grain/3.,.55);
        }
        tint*=1.+(detail-.5)*.36*near(1.,dist);
    }
    return tint*texCoord.y*shade;
}

void main() {
    float dist=length(world-eye.xyz), radius=effectParams[1].w;
    float space=effectParams[0].w;
    vec3 l=normalize(sun.xyz);
    if(materialParams.x>1.5) {
        vec3 p=toPlanet(world-eye.xyz)+effectParams[3].xyz;
        vec3 n=normalize(worldNormal);
        float grain=noise(p,1.)*.42+noise(p,.25)*.32+noise(p,.0625)*.26;
        float seam=abs(noise(p,.5)+.32*noise(p,.125)-.62);
        float stone=.21+grain*1.36+.18*smoothstep(.0,.08,seam)+.32*(noise(p,.03125)-.5);
        float sky=1.-.88*smoothstep(-.5,6.,texCoord.x)*smoothstep(0.,1.,-texCoord.y);
        vec3 light=mix(ambientLight(vec3(.38,.45,.6)*sky,n,dist),vec3(1.15,1.08,.92)*sky,smoothstep(-.2,1.,dot(n,l)));
        pixel=vec4(vec3(.24,.21,.18)*light*stone,1.);
        return;
    }
    if(materialParams.x>.5) {
        if(dist>1100. || (dist>870. && hash(ivec3(gl_FragCoord.xy,0),4096)<smoothstep(870.,1100.,dist))) discard;
        vec3 lit=treeColor(l,dist);
        if(effectParams[5].w>0.) {
            float shadow=cloudShadow((toPlanet(world-eye.xyz)+effectParams[4].xyz)/radius,toPlanet(l));
            lit*=mix(vec3(1.),vec3(.51,.655,.85),shadow);
        }
        pixel=vec4(lit,1.);
        return;
    }
    vec3 field=toPlanet(worldNormal);
    vec3 offset=toPlanet(world-eye.xyz);
    vec3 whole=offset+effectParams[4].xyz;
    vec3 up=normalize(whole);
    vec3 east=normalize(vec3(up.z,0.,-up.x)+vec3(1e-6,0.,0.));
    // Water is marked by an impossible slope and lies flat.
    // Taper narrow streams first. Keep the real channel width up close.
    bool river=texCoord.x>1000.01;
    if(river) {
        float limit=clamp((texCoord.x-1000.)*420.,2500.,12000.);
        if(abs(texCoord.y)>=1.-smoothstep(limit*.55,limit,dist)) discard;
    }
    vec2 slope=texCoord.x>500. ? vec2(0.) : texCoord;
    vec3 p=offset+effectParams[3].xyz;
    float large=noise(whole,2048.)*.65+noise(whole+517.,512.)*.35-.5;
    float wide=noise(p,128.)*.65+noise(p,64.)*.35-.5;
    float middle=noise(p,16.)*.65+noise(p,8.)*.35-.5;
    float fine=noise(p,2.)*.65+noise(p,1.)*.35-.5;
    float small=wide*near(128.,dist)*.6+middle*near(16.,dist)*.3+fine*near(2.,dist)*.1;
    // Slopes look steeper from far away, where only light tells them apart.
    vec3 n=normalize(toWorld(up-mix(1.2,4.,space)*(slope.x*east+slope.y*cross(up,east))));
    // Broad warm and cool families with a softened cel transition.
    float light=dot(n,l)+(texCoord.x>500. ? 0. : small*.16);
    float sunlit=mix(max(0.,light),smoothstep(.31,.52,light),.34);
    float shadow=0.;
    if(options.x>0. && dist<100.)
        shadow=(1.-visibility(n,l))*(1.-smoothstep(72.,100.,dist));
    // Apply the sun's shadow to direct light. Inside the walking volume
    // the probes already measure indirect visibility under the same roof.
    float live=probeGrid.x==0u ? 0. : 1.-smoothstep(24.,40.,dist);
    sunlit*=1.-shadow*live;
    vec3 shade=ambientLight(vec3(.30,.405,.56),n,dist)+sunlit*vec3(1.06,.935,.615);
    if(texCoord.x>500.) {
        vec3 bands=mix(vec3(.3,.38,.6),vec3(.6,.66,.8),edge(light-.25));
        bands=mix(bands,vec3(.95,.93,.86),edge(light-.55));
        bands=mix(bands,vec3(1.15,1.08,.92),edge(light-.82));
        shade=mix(shade,bands,.18*(1.-space));
    }
    float day=smoothstep(-.12,.1,dot(toWorld(up),l));
    shade*=mix(1.,mix(.35,1.,day),space);

    vec3 lit;
    if(texCoord.x>500.) {
        lit=waterLight(p,up,l,shade,-field.z,field.x,large,small,dist,river);
    } else {
        // Curvature lifts whole to the right height even far away.
        float height=length(whole)-radius;
        float footprint=max(length(dFdx(world)),length(dFdy(world)));
        float grit=0.;
        if(dist<80.) {
            // Ground detail in meters, anchored to the planet as the camera travels.
            grit=(noise(p,.5)-.5)*near(.5,dist)+.72*(noise(p,.125)-.5)*near(.125,dist)
                 +.5*(noise(p,.03125)-.5)*near(.03125,dist);
        }
        float close=1.-smoothstep(.025,.12,footprint);
        if(close>0.) {
            float grain=noise(p,.015625)-.5;
            grit+=close*(.65*(noise(p,.0625)-.5)+.85*grain*(1.-smoothstep(.008,.035,footprint)));
        }
        lit=landColor(field.x,max(field.y,0.),height,length(slope),max(field.z,0.),
                      large,small,grit,dist)*shade;
        // Send a lacy edge up the bank and expose darker wet sand as it recedes.
        float run=max(0.,field.z)*12.;
        if(dist<180. && field.z<.65 && field.x>0. && run<1.5) {
            float front=swash(p,effectParams[3].w);
            float wet=1.-smoothstep(max(.04,front-.19),max(.25,front+.16),run);
            float froth=1.-smoothstep(.025,.18,abs(run-front));
            float local=(1.-smoothstep(65.,180.,dist))*(1.-smoothstep(.24,.65,field.z));
            vec3 wash=mix(lit,vec3(.29,.29,.177)*shade,wet);
            wash+=vec3(.04,.12,.105)*wet*smoothstep(0.,.38,run);
            float bubbles=smoothstep(.26,.73,noise(p,.125));
            lit=mix(lit,mix(wash,vec3(.85,1.04,.94),froth*(.52+.48*bubbles)),local);
        }
        // In excavated ground negative rain carries the amount of overhead cover.
        float cover=clamp(-field.y/5000.,0.,1.);
        lit=mix(lit,vec3(.021,.018,.016)*(.75+.65*grit),cover);
        if(close>0.) {
            vec3 weight=pow(abs(up),vec3(6.));
            weight/=dot(weight,vec3(1.));
            vec3 q=p*4.;
            float blur=max(.004,footprint*2.);
            float stone=dot(weight,vec3(chips(q.yz,blur),chips(q.zx,blur),chips(q.xy,blur)));
            lit*=1.+stone*close*.49;
        }
    }
    vec3 view=(eye.xyz-world)/dist;
    if(texCoord.x>500.) {
        // Sunlight scatters over waves. Vary the spread in planet coordinates so
        // brighter patches stay with the water as the camera moves.
        float rough=large*(1.-smoothstep(300000.,650000.,dist));
        float alignment=clamp(dot(toWorld(up),normalize(l+view)),0.,1.);
        float glint=exp2((alignment-1.)*100.*(1.+rough));
        lit+=space*day*vec3(.055,.105,.14)*glint*(1.+1.5*rough);
    }
    if(effectParams[5].w>0.) {
        float clouds=cloudShadow(whole/radius,toPlanet(l));
        lit*=mix(vec3(1.),vec3(.51,.655,.85),clouds);
    }
    lit*=mix(vec3(1.),vec3(.37,.53,.74),shadow*(1.-live));
    // Moving highlights and foam have no stable surface velocity.
    float trust=frameFlag(temporalResolveConfidence) && texCoord.x>500. ? mix(.38,1.,smoothstep(40.,4000.,dist)) : 1.;
    pixel=vec4(lit,trust);
}
