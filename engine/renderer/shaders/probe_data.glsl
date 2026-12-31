// Mirrors engine/probe_volume.h and ProbeVolume::lookup. Values are irradiance
// divided by pi, before the receiver's albedo, metallic, Fresnel and occlusion.
struct ProbeLight {
    vec4 sky;
    vec4 bounce;
    vec4 emitters; // w stores directional sky occlusion, independent of emission.
};
// Mirrors ProbePlacement in engine/probe_volume.h. Offsets use cell units.
const uint PROBE_VALID=0u, PROBE_RELOCATED=1u, PROBE_INACTIVE=2u;
struct ProbePlacement {
    vec3 offset;
    uint state;
};
bool samePlacement(ProbePlacement a,ProbePlacement b) {
    return a.state==b.state && all(equal(a.offset,b.offset));
}
struct ProbeData {
    ProbeLight light[36];
    vec2 distanceMoments[144];
    ProbePlacement placement;
    vec4 samples; // Reflected, distance, remaining recovery updates, sky and emission.
};
