// Sample in planet coordinates so rotating the view never moves a front.
// Three-dimensional value noise has no longitude seam or polar singularity.
float cloudHash(ivec3 p) {
    uvec3 q=uvec3(p);
    uint h=q.x*374761393u+q.y*668265263u+q.z*2147483647u;
    h=(h^(h>>13))*1274126177u;
    return float(h^(h>>16))*(1./4294967296.);
}
// Keep large seed offsets out of the moving coordinates. Adding them before
// interpolation would quantize gentle drift into jumps of several meters.
float cloudNoise(vec3 position,float frequency) {
    vec3 offset=effectParams[5].xyz*frequency;
    vec3 p=position*frequency+fract(offset);
    ivec3 i=ivec3(floor(p))+ivec3(floor(offset));
    vec3 f=fract(p);
    f=f*f*(3.-2.*f);
    float value=0.;
    for(int n=0;n<8;n++) {
        ivec3 corner=ivec3(n&1,n>>1&1,n>>2);
        vec3 w=mix(1.-f,f,vec3(corner));
        value+=w.x*w.y*w.z*cloudHash(i+corner);
    }
    return value;
}

float cloudNoise(vec3 p) { return cloudNoise(p,1.); }

float cloudDensity(vec3 p,float fine) {
    float front=cloudNoise(p+9.);
    float billow=cloudNoise(p,2.13);
    float detail=cloudNoise(p,5.3)-.5+.65*(cloudNoise(p,11.7)-.5)
                 +.4*fine*(cloudNoise(p,23.)-.5);
    return .52*front+.48*billow+.34*detail;
}

// Radii of the cloud deck relative to sea level.
const float base=1.017, top=1.039;

// Both visible clouds and their shadows trace the same moving density field.
// The main drift wraps around the polar axis. Bounded offsets let high clouds
// and different latitude bands move apart without stretching fronts forever.
struct CloudSample {
    vec3 p;
    mat2 turn;
    float field;
    float eddy;
};
float sampleCloud(vec3 point,vec3 axis,float h,float fine,float local,out CloudSample cloud) {
    float wind=effectParams[6].x+effectParams[6].y*sin(6.*axis.y)
               +effectParams[6].z*(h-.5);
    mat2 drift=mat2(cos(wind),sin(wind),-sin(wind),cos(wind));
    axis.xz=drift*axis.xz;
    point.xz=drift*point.xz;
    // Keep the large fronts aligned throughout the layer. Smaller eddies
    // change with height, breaking up the bases and rounding the tops.
    float twist=.23*sin(5.*axis.y)+.25*(cloudNoise(axis*3.)-.5);
    float c=cos(twist), s=sin(twist);
    mat2 turn=mat2(c,s,-s,c);
    vec3 p=axis;
    p.xz=turn*axis.xz;
    p=p*vec3(4.,7.,4.);
    vec3 bend=vec3(cloudNoise(p),cloudNoise(p+17.),cloudNoise(p+41.))-.5;
    p+=.48*bend;
    float field=cloudDensity(p,fine);
    if(field<.26) return 0.;
    float eddy=cloudNoise(point*145.)-.5;
    if(local>0.) eddy+=local*(.55*(cloudNoise(point*355.)-.5)
                             +.25*(cloudNoise(point*710.)-.5));
    float profile=.24*pow(abs(2.*h-1.),2.)+mix(.075,.21,local)*eddy;
    float density=smoothstep(.45,.74,field-profile);
    density*=smoothstep(0.,.14,h)*(1.-smoothstep(.8,1.,h));
    cloud=CloudSample(p,turn*drift,field,eddy);
    return density;
}
