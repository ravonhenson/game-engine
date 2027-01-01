// Reciprocal depth and previous W / current W are affine over a triangle.
// Evaluate both at the unjittered pixel center. Near the horizon even a
// fraction of a pixel of jitter can change the sampled distance by metres.
// Take derivatives before any discard, in both opaque and decal passes.
vec2 motionDepth(float previousW) {
    vec2 plane=vec2(previousW,1.)*gl_FragCoord.w;
    vec2 center=plane+dFdx(plane)*temporalJitter.x+dFdy(plane)*temporalJitter.y;
    // At a silhouette the extrapolated point can cross the horizon.
    // Use the covered sample when extrapolation is ill-conditioned.
    if(!(center.y>.25*plane.y && center.y<4.*plane.y && center.x>0.)) center=plane;
    vec2 logs=log2(max(center,vec2(1e-20)));
    return vec2(logs.x-logs.y,-logs.y);
}
