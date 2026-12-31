// Mirrors engine/probe_volume.h and ProbeVolume::lookup. Values are irradiance
// divided by pi, before the receiver's albedo, metallic, Fresnel and occlusion.
struct ProbeLight {
    vec4 sky;
    vec4 bounce;
    vec4 emitters;
};
struct ProbeData {
    ProbeLight light[36];
    vec2 distanceMoments[144];
};
