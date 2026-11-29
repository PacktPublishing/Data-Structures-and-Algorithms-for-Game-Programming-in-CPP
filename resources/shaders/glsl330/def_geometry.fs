#version 330

in vec3 fragPosition; // World-space position from vertex shader
in vec3 fragNormal;   // World-space normal from vertex shader
in vec4 fragTangent;  // World-space tangent and handedness from vertex shader
in vec2 fragTexCoord; // Texture coordinates from vertex shader

uniform sampler2D texture0; // Albedo texture (MATERIAL_MAP_ALBEDO)
uniform sampler2D texture2; // Tangent-space normal map (MATERIAL_MAP_NORMAL)
uniform int useNormalMap;   // Set per model by DeferredRenderPass

layout(location = 0) out vec3 gPosition; // G-buffer position
layout(location = 1) out vec3 gNormal;   // G-buffer normal
layout(location = 2) out vec4 gAlbedo;   // G-buffer albedo

// Bends the interpolated vertex normal by the normal map, giving a world-space normal.
vec3 SurfaceNormal()
{
    vec3 N = normalize(fragNormal);
    if (useNormalMap == 0) return N;
    // Re-orthogonalize: interpolation (and CPU skinning, which skips tangents) can skew T.
    vec3 T = normalize(fragTangent.xyz - N*dot(N, fragTangent.xyz));
    vec3 B = cross(N, T)*fragTangent.w;
    vec3 tangentNormal = texture(texture2, fragTexCoord).rgb*2.0 - 1.0;
    return normalize(mat3(T, B, N)*tangentNormal);
}

void main() {
    gPosition = fragPosition;               // Write world-space position to G-buffer
    gNormal = SurfaceNormal();              // Write the (normal-mapped) world-space normal
    gAlbedo = vec4(texture(texture0, fragTexCoord).rgb, 0.5); // Albedo and specular strength
}
