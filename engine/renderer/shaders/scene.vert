#version 450
layout(location=0) in vec3 position;
layout(location=1) in vec3 normal;
layout(location=2) in vec2 uv;
layout(binding=0) uniform Frame { mat4 viewProjection; vec4 eye; vec4 lightPosition; vec4 intensity; };
layout(push_constant) uniform Object { mat4 model; vec4 tint; vec4 uvScale; };
layout(location=0) out vec3 worldNormal;
layout(location=1) out vec2 texCoord;
layout(location=2) out vec4 color;
layout(location=3) out vec3 world;
void main() {
    world = (model * vec4(position,1)).xyz;
    worldNormal = transpose(inverse(mat3(model))) * normal;
    texCoord = uv * uvScale.xy;
    color = tint;
    gl_Position = viewProjection * vec4(world,1);
}
