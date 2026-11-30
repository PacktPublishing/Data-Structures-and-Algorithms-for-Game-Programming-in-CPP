#version 330

in vec2 fragTexCoord;
#ifdef FORWARD_PASS
in vec3 fragPosition;
in vec3 fragNormal;
in vec4 fragTangent;
uniform sampler2D texture0;
uniform sampler2D texture2;  // Tangent-space normal map
uniform int useNormalMap;

// Same normal-map logic as def_geometry.fs, so forward and deferred match.
vec3 SurfaceNormal()
{
    vec3 N = normalize(fragNormal);
    if (useNormalMap == 0) return N;
    vec3 T = normalize(fragTangent.xyz - N*dot(N, fragTangent.xyz));
    vec3 B = cross(N, T)*fragTangent.w;
    vec3 tangentNormal = texture(texture2, fragTexCoord).rgb*2.0 - 1.0;
    return normalize(mat3(T, B, N)*tangentNormal);
}
#else
uniform sampler2D gNormal;
uniform sampler2D gAlbedo;
uniform sampler2D gDepth;
uniform mat4 invViewProj;  // Clip space -> world space, to rebuild positions from depth
uniform int writeDepth;
uniform int displayMode;   // 0 position, 1 normal, 2 albedo, 3 shaded, 5 shadow only, 6 light heatmap

// Tiled light culling, built on the CPU by DeferredRenderPass::BuildLightGrid():
// each screen tile has a bitmask of the point lights that can reach it. The mask is
// stored 24 bits per float channel (floats hold integers exactly up to 2^24), in
// MASK_TEXELS consecutive RGBA32F texels per tile.
uniform sampler2D lightGrid;
uniform int useLightGrid;
uniform int tileSize;
uniform vec2 gBufferSize;

// Inverse of PackNormal in def_geometry.fs.
vec3 UnpackNormal(vec4 encoded)
{
    vec4 bytes = floor(encoded*255.0 + 0.5);
    vec2 octahedral = (bytes.xy*256.0 + bytes.zw)/65535.0*2.0 - 1.0;
    vec3 n = vec3(octahedral, 1.0 - abs(octahedral.x) - abs(octahedral.y));
    if (n.z < 0.0)
        n.xy = (1.0 - abs(n.yx))*vec2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    return normalize(n);
}
#endif

#ifndef LIGHT_COUNT
#define LIGHT_COUNT 100   // DeferredRenderPass injects its LightCount here
#endif
const int LIGHT_BITS = 24;
const int MASK_CHANNELS = (LIGHT_COUNT + LIGHT_BITS - 1)/LIGHT_BITS;
const int MASK_TEXELS = (MASK_CHANNELS + 3)/4;
uniform vec3 lightPositions[LIGHT_COUNT];
uniform vec3 lightColors[LIGHT_COUNT];
uniform float lightRadius;       // Point lights fade to zero here (matches the CPU culling)
uniform vec3 viewPosition;

// Diffuse + specular from point light i, fading smoothly to zero at lightRadius.
vec3 PointLight(int i, vec3 position, vec3 normal, vec3 viewDirection, vec4 albedoSpec)
{
    vec3 lightVector = lightPositions[i] - position;
    float distanceSquared = dot(lightVector, lightVector);
    float radiusSquared = lightRadius*lightRadius;
    if (distanceSquared >= radiusSquared) return vec3(0.0);
    vec3 lightDirection = lightVector*inversesqrt(max(distanceSquared, 0.0001));
    float diffuseAmount = max(dot(normal, lightDirection), 0.0);
    vec3 halfwayDirection = normalize(lightDirection + viewDirection);
    float specularAmount = pow(max(dot(normal, halfwayDirection), 0.0), 32.0)*albedoSpec.a;
    float fade = 1.0 - distanceSquared/radiusSquared;
    return (diffuseAmount*albedoSpec.rgb + specularAmount)*lightColors[i]*fade*fade*0.65;
}

// Directional "sun" light with a PCF shadow map (rendered by LitDepthRenderPass)
uniform int sunEnabled;
uniform int shadowEnabled;
uniform vec3 sunDirection;       // Direction the light travels, from light toward its target
uniform vec3 sunColor;
uniform mat4 lightVP;            // Exact view-projection used to render the shadow map
uniform sampler2D shadowMap;
uniform int shadowMapResolution;
uniform float shadowNormalOffset;  // World units to push the lookup off the surface (~1.5 texels)
uniform vec2 shadowDepthBias;      // Depth-buffer units: x constant, y extra at grazing angles

out vec4 fragColor;

// Returns 1.0 when fully lit by the sun, 0.0 when fully shadowed.
float SunVisibility(vec3 position, vec3 normal, vec3 toLight)
{
    if (shadowEnabled == 0) return 1.0;

    float NdotL = clamp(dot(normal, toLight), 0.0, 1.0);
    // Normal offset: look up a point slightly off the surface to avoid shadow acne.
    vec4 lightSpace = lightVP*vec4(position + normal*shadowNormalOffset, 1.0);
    vec3 coords = lightSpace.xyz/lightSpace.w*0.5 + 0.5;
    // The shadow map only covers a range around the camera; beyond it everything is lit.
    vec2 edgeDistance = abs(coords.xy*2.0 - 1.0);
    float edge = max(edgeDistance.x, edgeDistance.y);
    if (coords.z > 1.0 || edge >= 1.0) return 1.0;

    // Slope-scaled depth bias, larger where the surface grazes the light.
    float bias = shadowDepthBias.x + shadowDepthBias.y*(1.0 - NdotL);
    vec2 texelSize = vec2(1.0/float(shadowMapResolution));
    float lit = 0.0;
    // 3x3 percentage-closer filtering softens the shadow edge.
    for (int x = -1; x <= 1; ++x)
    {
        for (int y = -1; y <= 1; ++y)
        {
            float occluderDepth = texture(shadowMap, coords.xy + texelSize*vec2(x, y)).r;
            lit += coords.z - bias > occluderDepth ? 0.0 : 1.0;
        }
    }
    // Fade shadows out over the outer 15% of the map so its border never shows as a line.
    return mix(lit/9.0, 1.0, smoothstep(0.85, 1.0, edge));
}

void main()
{
#ifdef FORWARD_PASS
    vec3 normal = SurfaceNormal();
    vec4 albedoSpec = vec4(texture(texture0, fragTexCoord).rgb, 0.5);
#else
    float depth = texture(gDepth, fragTexCoord).r;
    gl_FragDepth = writeDepth != 0 ? depth : 0.0;
    vec4 albedoSpec = texture(gAlbedo, fragTexCoord);
    if (albedoSpec.a == 0.0)
    {
        fragColor = vec4(vec3(13.0, 15.0, 20.0)/255.0, 1.0);
        return;
    }
    // Rebuild the world position: screen uv + depth -> clip space -> world space.
    vec4 world = invViewProj*vec4(vec3(fragTexCoord, depth)*2.0 - 1.0, 1.0);
    vec3 fragPosition = world.xyz/world.w;
    vec3 normal = UnpackNormal(texture(gNormal, fragTexCoord));
    if (displayMode < 3)
    {
        vec3 debugColor = displayMode == 0 ? fragPosition/14.0 + 0.5 :
                          displayMode == 1 ? normal*0.5 + 0.5 : albedoSpec.rgb;
        fragColor = vec4(debugColor, 1.0);
        return;
    }
    // This pixel's tile: fetch its whole light mask once (MASK_TEXELS texels).
    ivec2 tile = ivec2(fragTexCoord*gBufferSize)/tileSize;
    vec4 lightMask[MASK_TEXELS];
    for (int t = 0; t < MASK_TEXELS; ++t)
        lightMask[t] = useLightGrid != 0 ? texelFetch(lightGrid, ivec2(tile.x*MASK_TEXELS + t, tile.y), 0) : vec4(0.0);
    if (displayMode == 6)
    {
        // Heatmap of how many point lights this pixel evaluates: blue (0) -> green -> red (all).
        int tileLightCount = useLightGrid != 0 ? 0 : LIGHT_COUNT;
        for (int word = 0; word < MASK_CHANNELS && useLightGrid != 0; ++word)
            for (uint bits = uint(lightMask[word/4][word % 4]); bits != 0u; bits &= bits - 1u)
                ++tileLightCount;
        float t = float(tileLightCount)/float(LIGHT_COUNT);
        vec3 heat = clamp(vec3(2.0*t - 0.5, 1.5 - abs(4.0*t - 1.5), 1.0 - 3.0*t), 0.0, 1.0);
        fragColor = vec4(mix(vec3(dot(albedoSpec.rgb, vec3(0.3))), heat, 0.75), 1.0);
        return;
    }
#endif
    vec3 color = albedoSpec.rgb*0.08;
    vec3 viewDirection = normalize(viewPosition - fragPosition);

    if (sunEnabled != 0)
    {
        vec3 toSun = -normalize(sunDirection);
        float visibility = SunVisibility(fragPosition, normal, toSun);
#ifndef FORWARD_PASS
        if (displayMode == 5)
        {
            fragColor = vec4(vec3(visibility), 1.0);
            return;
        }
#endif
        float diffuseAmount = max(dot(normal, toSun), 0.0);
        vec3 halfwayDirection = normalize(toSun + viewDirection);
        float specularAmount = diffuseAmount > 0.0 ?
            pow(max(dot(normal, halfwayDirection), 0.0), 32.0)*albedoSpec.a : 0.0;
        color += (diffuseAmount*albedoSpec.rgb + specularAmount)*sunColor*visibility;
    }

#ifdef FORWARD_PASS
    // Forward: every fragment tests every light.
    for (int i = 0; i < LIGHT_COUNT; ++i)
        color += PointLight(i, fragPosition, normal, viewDirection, albedoSpec);
#else
    if (useLightGrid != 0)
    {
        // Deferred + tiled culling: visit only the lights whose bit is set for this tile.
        for (int word = 0; word < MASK_CHANNELS; ++word)
        {
            uint bits = uint(lightMask[word/4][word % 4]);
            while (bits != 0u)
            {
                uint lowest = bits & (~bits + 1u);  // Isolate the lowest set bit
                int light = word*LIGHT_BITS + int(log2(float(lowest)) + 0.5);
                color += PointLight(light, fragPosition, normal, viewDirection, albedoSpec);
                bits ^= lowest;
            }
        }
    }
    else
    {
        for (int i = 0; i < LIGHT_COUNT; ++i)
            color += PointLight(i, fragPosition, normal, viewDirection, albedoSpec);
    }
#endif

    fragColor = vec4(color, 1.0);
}
