struct Instance {
    vec3 position;
    float yaw;
    uint model, pose;
    float scale;
    uint reserved;
};

#ifdef CULL_STAGE
layout(std430,set=0,binding=0) readonly buffer Population { Instance instances[]; };
layout(std430,set=0,binding=1) writeonly buffer Visible { uint indices[]; };
#else
layout(std430,set=2,binding=0) readonly buffer Population { Instance instances[]; };
layout(std430,set=2,binding=1) readonly buffer Visible { uint indices[]; };
layout(std430,set=2,binding=2) readonly buffer Skeleton { mat4 poses[]; };
layout(location=4) in uint joint;
layout(push_constant) uniform Object {
    mat4 model;
    vec4 tint, parameters, maps;
    uvec4 batch;  // enabled, base index, joints per pose
};

mat4 objectTransform() {
    if (batch.x == 0) return model;
    Instance inst = instances[indices[batch.y + gl_InstanceIndex]];
    float s = sin(inst.yaw) * inst.scale, c = cos(inst.yaw) * inst.scale;
    mat4 placement = mat4(vec4(c,0,-s,0),vec4(0,inst.scale,0,0),
                          vec4(s,0,c,0),vec4(inst.position,1));
    mat4 m = placement * model;
    if (batch.z > 0) m *= poses[inst.pose * batch.z + joint];
    return m;
}
#endif
