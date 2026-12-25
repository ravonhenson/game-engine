#version 450
layout(binding=0) uniform Frame { mat4 viewProjection; vec4 eye; vec4 lightPosition; vec4 intensity; };
layout(location=0) in vec3 worldNormal;
layout(location=1) in vec2 texCoord;
layout(location=2) in vec4 color;
layout(location=3) in vec3 world;
layout(binding=1) uniform sampler2D albedo;
layout(location=0) out vec4 pixel;
void main() {
    vec3 n = normalize(worldNormal);
    vec3 light = normalize(vec3(-.55,1,.45));
    vec3 ambient = mix(vec3(.065,.06,.1), vec3(.19,.24,.34), .5+.5*n.y);
    vec3 irradiance = ambient + vec3(.34,.37,.45) * max(0,dot(n, light));
    vec3 base = texture(albedo,texCoord).rgb * color.rgb;
    vec3 delta = lightPosition.xyz - world;
    vec3 point = delta / max(length(delta), .001);
    vec3 view = normalize(eye.xyz - world);
    vec3 radiance = intensity.rgb / (1.0 + dot(delta,delta));
    float diffuse = max(0.0,dot(n,point));
    float highlight = pow(max(0.0,dot(reflect(-point,n),view)),32.0);
    vec3 lit = base * (irradiance + color.a + radiance*diffuse);
    lit += radiance * highlight * diffuse * .45;

    // Soft halo around a bright point, clipped at the visible surface.
    vec3 toLight = lightPosition.xyz-eye.xyz;
    float along = clamp(dot(toLight,-view),0.0,length(world-eye.xyz));
    float distanceToRay = length(toLight + along*view);
    lit += intensity.rgb * .032 * exp(-2.6*distanceToRay);
    pixel = vec4(lit,1);
}
