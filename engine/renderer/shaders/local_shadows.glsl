// Signed, one-based address into the per-frame face table. Positive
// addresses select six cube faces, negative addresses one spotlight.
layout(set=0,binding=13) uniform sampler2D localDepth;

// Use the rasterized triangle plane for depth comparisons. Interpolated
// lighting normals bend across edges and can produce broad self-shadows.
// Evaluate the derivatives before entering any divergent per-light loop.
vec3 receiverPlane(vec3 p,vec3 fallback) {
    if(localSettings.y==0.)return fallback;
    vec3 plane=cross(dFdx(p),dFdy(p));
    return dot(plane,plane)>1e-30 ? normalize(plane):fallback;
}

uint cubeSide(vec3 ray) {
    vec3 a=abs(ray);
    if(a.x>=max(a.y,a.z)) return ray.x>=0. ? 0u:1u;
    if(a.y>=a.z) return ray.y>=0. ? 2u:3u;
    return ray.z>=0. ? 4u:5u;
}

// Return the distance to a blocker along the central light axis, zero
// for a visible sample. Choose a fresh face for every tap at a cube seam.
float blocker(uint first,bool mayCross,uint centerFace,LocalShadowFace f,
              vec3 ray,vec3 axis,vec3 receiver,vec3 normal,float radius) {
    // All taps normally share one projection. Only a seam crossing
    // requires another nonuniform read of the face table.
    if(mayCross) {
        uint side=cubeSide(ray);
        if(side!=centerFace)f=localFaces[first+side];
    }
    float z=dot(ray,f.forwardRange.xyz);
    if(z<=0.)return 0.;
    vec2 projected=vec2(dot(ray,f.sideTan.xyz),dot(ray,f.upTile.xyz))/(z*f.sideTan.w);
    // A finite spotlight can illuminate a sliver beyond its center cone.
    // Out-of-projection taps have no map. Never stretch a border texel.
    if(!mayCross && any(greaterThan(abs(projected),vec2(1.))))return 0.;
    float side=localSettings.x;
    vec2 pixel=clamp(floor((projected*.5+.5)*side),vec2(0),vec2(side-1.));
    uint tile=uint(f.upTile.w);
    ivec2 at=ivec2(vec2(tile%8u,tile/8u)*side+pixel);
    float depth=texelFetch(localDepth,at,0).r;
    if(depth>=1.)return 0.;

    // Intersect the exact sampled texel ray with the receiver plane.
    // Wide filters can hit the same plane much closer than the receiver
    // (e.g. a bulb just below a ceiling). Never raise that near hit.
    vec2 p=((pixel+.5)*2./side-1.)*f.sideTan.w;
    vec3 tap=f.forwardRange.xyz+p.x*f.sideTan.xyz+p.y*f.upTile.xyz;
    float center=dot(receiver,f.forwardRange.xyz);
    if(center<=0.)return 0.;
    float slope=dot(normal,tap);
    float plane=abs(slope)>1e-5 ? dot(normal,receiver)/slope : center;
    // A wall past the receiving surface along the light axis cannot
    // block this point, even when a wide tap hits it before the plane.
    float along=dot(tap,axis);
    if(along<=0.)return 0.;
    float extent=dot(receiver,axis)/along;
    float distanceZ=plane>0. ? min(plane,extent):min(center,extent);
    float bias=localSettings.w*2.*center*f.sideTan.w/side;
    if(distanceZ-bias<=f.originNear.w || depth>=1.-f.originNear.w/(distanceZ-bias)-2e-7)
        return 0.;
    // The traced segment stops at the near surface of the emitter.
    // Geometry inside the sphere cannot hide that surface.
    float hit=f.originNear.w/(1.-depth);
    if(hit*hit*dot(tap,tap)<radius*radius)return 0.;
    return hit*along;
}

// A fixed equal-area disk in light space avoids screen-locked noise and
// temporal shimmer. The golden angle is independent of the filter budget.
vec2 shadowDisk(uint i,uint count) {
    // Opposite pairs cancel the first-order illumination gradient. When
    // the budget is odd, one equal-area central cell goes to the pole.
    uint center=count&1u;
    if(i<center)return vec2(0.);
    uint j=i-center;
    float angle=float(j/2u)*2.39996323;
    float radius=sqrt(float((j&~1u)+1u+center)/float(count));
    return ((j&1u)==0u ? radius:-radius)*vec2(cos(angle),sin(angle));
}

vec3 emitterTangent(vec3 wi) {
    return normalize(cross(abs(wi.y)>.98?vec3(1,0,0):vec3(0,1,0),wi));
}

float localVisibility(vec3 position,vec3 normal,vec3 wi,vec2 source,out uvec2 occluded) {
    occluded=uvec2(0);
    if(source.y==0. || source.y>64.)return 1.;
    uint first=uint(abs(source.y))-1u;
    bool cube=source.y>0.;
    vec3 axis=-wi;
    uint centerFace=cube?cubeSide(axis):0u;
    LocalShadowFace f=localFaces[first+centerFace];
    vec3 d=position-f.originNear.xyz;
    float z=dot(d,f.forwardRange.xyz);
    if(z<=f.originNear.w)return 1.;
    float central=blocker(first,false,centerFace,f,axis,axis,d,normal,source.x);
    float hard=central>0. ? 0.:1.;
    uint filterMode=uint(localSettings.y);
    if(filterMode<=1u || (filterMode==3u && source.x<=0.))return hard;
    float texel=2.*f.sideTan.w/localSettings.x;
    if(filterMode==2u) {
        float scale=texel*dot(axis,f.forwardRange.xyz);
        float sum=hard;
        for(int y=-1;y<=1;++y)for(int x=-1;x<=1;++x) {
            if(x==0 && y==0)continue;
            vec3 q=axis+scale*(float(x)*f.sideTan.xyz+float(y)*f.upTile.xyz);
            if(blocker(first,cube,centerFace,f,q,axis,d,normal,source.x)<=0.)sum+=1.;
        }
        return sum/9.;
    }

    // Perspective contact hardening. A blocker at B in front of a surface
    // at D subtends a penumbra of angular radius R * (1/B - 1/D).
    float distanceM=length(d);
    vec3 u=emitterTangent(wi);
    vec3 v=cross(wi,u);
    uint samples=uint(localSettings.z);
    uint search=clamp(samples/2u,6u,24u);
    // A sample at depth B and angular offset t can only block the
    // emitter if its offset B*t fits inside the cone seen from D.
    // This rejects nearby side walls where two lit planes meet.
    float sourceTan=source.x*inversesqrt(max(1.e-8,distanceM*distanceM-source.x*source.x));
    float span=min(.6,max(texel,2.*sourceTan));
    // Signed distance to the nearest diagonal plane of the cube.
    // A disk that fits in the face cannot change projections.
    float margin=(dot(axis,f.forwardRange.xyz)-max(abs(dot(axis,f.sideTan.xyz)),
                                                   abs(dot(axis,f.upTile.xyz))))*.70710678;
    bool searchSeam=cube && margin<=span+1e-6;
    float sum=central, count=central>0. ? 1.:0.;
    for(uint j=0u;j<search;++j) {
        // Concentrate search samples near contact. The final visibility
        // test below still covers equal areas of the penumbra.
        vec2 t=shadowDisk(j,search);
        t*=length(t)*span;
        float b=blocker(first,searchSeam,centerFace,f,axis+u*t.x+v*t.y,axis,d,normal,source.x);
        if(b>0. && length(t)*b<=sourceTan*(distanceM-b)) {sum+=b;count+=1.;}
    }
    if(count==0.)return 1.;
    // Project each sampled emitter direction at the estimated blocker
    // depth. The bitmask keeps the same direction and BRDF associated
    // even when only a fraction of a polished highlight is visible.
    float ratio=distanceM*count/sum-1.;
    if(sourceTan*ratio<.1*texel)return hard;
    float cap=(source.x*source.x/(distanceM*distanceM))/(1.+inversesqrt(1.+sourceTan*sourceTan));
    bool filterSeam=cube && margin<=min(.6,sourceTan*ratio)+1e-6;
    float lit=0.;
    for(uint j=0u;j<samples;++j) {
        vec2 p=shadowDisk(j,samples);
        float h=cap*dot(p,p);
        float angle=sqrt(cap*(2.-h))/max(1.-h,1e-6);
        vec2 t=p*min(.6,angle*ratio);
        float b=blocker(first,filterSeam,centerFace,f,axis+u*t.x+v*t.y,axis,d,normal,source.x);
        if(b>0. && length(t)*b>sourceTan*(distanceM-b)) {
            // The hit is outside the physical source cone. Reproject once
            // at this depth, which is closer to the receiver than the mean.
            vec2 q=p*(angle*max(0.,distanceM/b-1.));
            b=blocker(first,filterSeam,centerFace,f,axis+u*q.x+v*q.y,axis,d,normal,source.x);
        }
        if(b<=0.)lit+=1.;
        else occluded[j>>5u]|=1u<<(j&31u);
    }
    return lit/float(samples);
}

float localVisibility(vec3 position,vec3 normal,vec3 wi,vec2 source) {
    uvec2 mask;
    return localVisibility(position,normal,wi,source,mask);
}
