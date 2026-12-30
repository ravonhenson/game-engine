struct Instance {
    vec3 position;
    float yaw;
    uint model, pose;
    float scale;
    uint objectId;
};

#ifdef CULL_STAGE
layout(std430,set=0,binding=0) readonly buffer Population { Instance instances[]; };
layout(std430,set=0,binding=1) writeonly buffer Visible { uint indices[]; };
#else
layout(std430,set=2,binding=0) readonly buffer Population { Instance instances[]; };
layout(std430,set=2,binding=1) readonly buffer Visible { uint indices[]; };
layout(std430,set=2,binding=2) readonly buffer Skeleton { mat4 poses[]; };
layout(location=4) in uvec4 joints;
layout(location=5) in vec4 weights;
layout(push_constant) uniform Object {
    mat4 model;
    vec4 tint, parameters, maps;
    // flags, object/instance base, geometry/joint count, material/model index.
    // The last word is the split index in the shadow pass.
    uvec4 batch;
};

mat4 instancePlacement(vec3 at, float yaw, float scale) {
    float s = sin(yaw) * scale, c = cos(yaw) * scale;
    return mat4(vec4(c,0,-s,0),vec4(0,scale,0,0),vec4(s,0,c,0),vec4(at,1));
}
mat4 objectTransform(out uint objectId) {
    objectId = batch.y;
    if ((batch.x & 1u) == 0u) return model;
    Instance inst = instances[indices[batch.y + gl_InstanceIndex]];
    objectId = inst.objectId;
    mat4 m = instancePlacement(inst.position,inst.yaw,inst.scale) * model;
    if (batch.z > 0) {
        uint base = inst.pose * batch.z;
        mat4 skin = weights.x * poses[base + joints.x];
        if (weights.y > 0) skin += weights.y * poses[base + joints.y];
        if (weights.z > 0) skin += weights.z * poses[base + joints.z];
        if (weights.w > 0) skin += weights.w * poses[base + joints.w];
        m *= skin;
    }
    return m;
}
mat4 objectTransform() {
    uint ignored;
    return objectTransform(ignored);
}
#endif
