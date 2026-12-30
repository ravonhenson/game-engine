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
} pushed;

// Direct and indirect draws share vertex processing. The latter use a
// firstInstance-addressed pair (object row, original population index).
layout(std430,set=2,binding=5) readonly buffer Payload { uvec4 records[]; };
mat4 model;
vec4 tint, parameters, maps;
uvec4 batch;
uvec2 surfaceIds;
#ifdef INDEXED_TEXTURES
layout(location=10) flat out uint mapBase;
#endif
uint sourceIndex, historyIndex, historyBase, vertexBase, objectLod;

void loadObject() {
    batch=pushed.batch;
    sourceIndex=historyBase=vertexBase=objectLod=0u;
    if ((batch.x&128u)==0u) {
        model=pushed.model;
        tint=pushed.tint;
        parameters=pushed.parameters;
        maps=pushed.maps;
        historyIndex=batch.w;
        surfaceIds=batch.zw;
        if ((batch.x&1u)!=0u) {
            sourceIndex=indices[batch.y+gl_InstanceIndex];
            historyIndex=(batch.w>>1u)+3u*sourceIndex;
            objectLod=batch.w&1u;
        }
        return;
    }
    uint row=indices[2u*gl_InstanceIndex];
    sourceIndex=indices[2u*gl_InstanceIndex+1u];
    model=mat4(uintBitsToFloat(records[row]),uintBitsToFloat(records[row+1u]),
               uintBitsToFloat(records[row+2u]),uintBitsToFloat(records[row+3u]));
    uvec4 object=records[row+4u], mesh=records[object.x];
    uint mat=object.y;
    tint=uintBitsToFloat(records[mat]);
    parameters=uintBitsToFloat(records[mat+1u]);
    maps=uintBitsToFloat(records[mat+2u]);
    uvec4 info=records[mat+3u];
    batch=uvec4(info.x,object.z,pushed.batch.z,pushed.batch.w);
    vertexBase=mesh.z;
    surfaceIds=uvec2(mesh.w,records[row+5u].w);
#ifdef INDEXED_TEXTURES
    mapBase=((info.z-1u)%256u)*5u;
#endif
    historyIndex=object.w+3u*sourceIndex;
    historyBase=pushed.batch.y;
    objectLod=records[row+5u].z&1u;
}

mat4 instancePlacement(vec3 at, float yaw, float scale) {
    float s = sin(yaw) * scale, c = cos(yaw) * scale;
    return mat4(vec4(c,0,-s,0),vec4(0,scale,0,0),vec4(s,0,c,0),vec4(at,1));
}
mat4 objectTransform(out uint objectId) {
    objectId = batch.y;
    if ((batch.x & 1u) == 0u) return model;
    Instance inst = instances[sourceIndex];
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
