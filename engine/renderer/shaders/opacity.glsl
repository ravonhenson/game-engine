// See Resources::draw. Opaque glTF materials ignore all sources of alpha.
float materialOpacity(uint flags, float sampleAlpha) {
    if((flags&96u)==0u) return 1.;
    float coverage=sampleAlpha*(float((flags>>8)&4095u)/4094.);
    if((flags&32u)!=0u) {
        if(coverage<float(flags>>20)/4094.) discard;
        return 1.;
    }
    return coverage;
}
