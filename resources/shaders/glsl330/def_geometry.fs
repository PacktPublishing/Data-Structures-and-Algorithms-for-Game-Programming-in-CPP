#version 330

in vec3 fragPosition; // World-space position from vertex shader
in vec3 fragNormal;   // World-space normal from vertex shader
in vec4 fragTangent;  // World-space tangent and handedness from vertex shader
in vec2 fragTexCoord; // Texture coordinates from vertex shader

uniform sampler2D texture0; // Albedo texture (MATERIAL_MAP_ALBEDO)
uniform sampler2D texture2; // Tangent-space normal map (MATERIAL_MAP_NORMAL)
uniform int useNormalMap;   // Set per model by DeferredRenderPass

// No position output: the lighting pass rebuilds world positions from the depth buffer.
layout(location = 0) out vec4 gNormal;   // G-buffer normal, octahedral 2x16 bits packed in RGBA8
layout(location = 1) out vec4 gAlbedo;   // G-buffer albedo

// Octahedral encoding folds the unit sphere onto a square, so a normal fits in two
// numbers. Each is kept at 16-bit precision by splitting it over two 8-bit channels:
// 4 bytes per pixel instead of 8 for a half-float RGBA normal, with no visible loss.
vec4 PackNormal(vec3 n)
{
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    vec2 signs = vec2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    vec2 octahedral = n.z >= 0.0 ? n.xy : (1.0 - abs(n.yx))*signs;
    vec2 quantized = floor(clamp(octahedral*0.5 + 0.5, 0.0, 1.0)*65535.0 + 0.5);
    vec2 high = floor(quantized/256.0);
    return vec4(high, quantized - high*256.0)/255.0;
}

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
    gNormal = PackNormal(SurfaceNormal());              // Write the (normal-mapped) world-space normal
    gAlbedo = vec4(texture(texture0, fragTexCoord).rgb, 0.5); // Albedo and specular strength
}
