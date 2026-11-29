#version 330

layout(location = 0) in vec3 vertexPosition;
layout(location = 1) in vec2 vertexTexCoord;
layout(location = 2) in vec3 vertexNormal;
layout(location = 4) in vec4 vertexTangent;  // xyz tangent, w handedness; (1,0,0,1) when a mesh has none

uniform mat4 matModel;      // Model matrix
uniform mat4 matView;       // View matrix
uniform mat4 matProjection; // Projection matrix

out vec3 fragPosition;   // World-space position to fragment shader
out vec3 fragNormal;     // World-space normal to fragment shader
out vec4 fragTangent;    // World-space tangent (xyz) and handedness (w)
out vec2 fragTexCoord;   // Texture coordinates to fragment shader

void main() {
    vec4 worldPosition = matModel * vec4(vertexPosition, 1.0); // Transform to world space
    fragPosition = worldPosition.xyz;                      // Pass world-space position
    fragNormal = transpose(inverse(mat3(matModel))) * vertexNormal; // Transform normal to world space
    fragTangent = vec4(mat3(matModel) * vertexTangent.xyz, vertexTangent.w); // Tangents follow the surface
    fragTexCoord = vertexTexCoord;                         // Pass texture coordinates

    gl_Position = matProjection * matView * worldPosition;       // Transform to clip space
}
