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
// maskTexelsPerTile consecutive RGBA32F texels per tile. Tiles follow each other in
// row-major order (tile.y*tilesX + tile.x), wrapped into rows like the light data.
uniform sampler2D lightGrid;
uniform int useLightGrid;
uniform int tileSize;
uniform int tilesX;
uniform int maskTexelsPerTile;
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

// Point lights live in a texture, not in uniforms, so their number is not limited by the
// GPU's uniform space and changing it needs no shader rebuild. Each light is two RGBA32F
// texels: (position.xyz, radius) then (color.rgb, intensity). Light i starts at texel 2*i;
// texels wrap into rows of 2^TEXTURE_ROW_SHIFT, which DeferredRenderPass injects.
#ifndef TEXTURE_ROW_SHIFT
#define TEXTURE_ROW_SHIFT 10
#endif
const int TEXTURE_ROW_WIDTH = 1 << TEXTURE_ROW_SHIFT;
const int LIGHT_BITS = 24;
uniform sampler2D lightData;
uniform int lightCount;
uniform vec3 viewPosition;

// Texel index -> coordinates in a texture whose texels wrap into TEXTURE_ROW_WIDTH-wide rows.
ivec2 RowTexel(int index)
{
    return ivec2(index & (TEXTURE_ROW_WIDTH - 1), index >> TEXTURE_ROW_SHIFT);
}

// Diffuse + specular from point light i, whose first texel (position, radius) the caller has
// already fetched; fades smoothly to zero at the light's radius.
vec3 PointLightFrom(int i, vec4 positionRadius, vec3 position, vec3 normal, vec3 viewDirection, vec4 albedoSpec)
{
    vec3 lightVector = positionRadius.xyz - position;
    float distanceSquared = dot(lightVector, lightVector);
    float radiusSquared = positionRadius.w*positionRadius.w;
    if (distanceSquared >= radiusSquared) return vec3(0.0);
    vec4 colorIntensity = texelFetch(lightData, RowTexel(2*i + 1), 0);  // Only for lights in reach
    vec3 lightDirection = lightVector*inversesqrt(max(distanceSquared, 0.0001));
    float diffuseAmount = max(dot(normal, lightDirection), 0.0);
    vec3 halfwayDirection = normalize(lightDirection + viewDirection);
    float specularAmount = pow(max(dot(normal, halfwayDirection), 0.0), 32.0)*albedoSpec.a;
    float fade = 1.0 - distanceSquared/radiusSquared;
    return (diffuseAmount*albedoSpec.rgb + specularAmount)*colorIntensity.rgb*colorIntensity.a*fade*fade*0.65;
}

vec3 PointLight(int i, vec3 position, vec3 normal, vec3 viewDirection, vec4 albedoSpec)
{
    return PointLightFrom(i, texelFetch(lightData, RowTexel(2*i), 0), position, normal, viewDirection, albedoSpec);
}

// Every light, for paths without culling. The position texels are fetched eight at a time
// before any is used, so the GPU can overlap those reads instead of waiting on each in turn.
vec3 AllPointLights(vec3 position, vec3 normal, vec3 viewDirection, vec4 albedoSpec)
{
    vec3 color = vec3(0.0);
    int i = 0;
    for (; i + 8 <= lightCount; i += 8)
    {
        vec4 lights[8];
        for (int k = 0; k < 8; ++k) lights[k] = texelFetch(lightData, RowTexel(2*(i + k)), 0);
        for (int k = 0; k < 8; ++k) color += PointLightFrom(i + k, lights[k], position, normal, viewDirection, albedoSpec);
    }
    for (; i < lightCount; ++i)
        color += PointLight(i, position, normal, viewDirection, albedoSpec);
    return color;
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
    // This pixel's tile and where its light mask starts; mask texels are fetched as needed.
    ivec2 tile = ivec2(fragTexCoord*gBufferSize)/tileSize;
    int maskStart = (tile.y*tilesX + tile.x)*maskTexelsPerTile;
    int maskChannels = (lightCount + LIGHT_BITS - 1)/LIGHT_BITS;
    if (displayMode == 6)
    {
        // Heatmap of how many point lights this pixel evaluates: blue (0) -> green -> red (all).
        int tileLightCount = useLightGrid != 0 ? 0 : lightCount;
        vec4 mask = vec4(0.0);
        for (int word = 0; word < maskChannels && useLightGrid != 0; ++word)
        {
            if ((word & 3) == 0) mask = texelFetch(lightGrid, RowTexel(maskStart + (word >> 2)), 0);
            for (uint bits = uint(mask[word & 3]); bits != 0u; bits &= bits - 1u)
                ++tileLightCount;
        }
        float t = float(tileLightCount)/float(max(lightCount, 1));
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
    color += AllPointLights(fragPosition, normal, viewDirection, albedoSpec);
#else
    if (useLightGrid != 0)
    {
        // Deferred + tiled culling: visit only the lights whose bit is set for this tile.
        vec4 mask = vec4(0.0);
        for (int word = 0; word < maskChannels; ++word)
        {
            if ((word & 3) == 0) mask = texelFetch(lightGrid, RowTexel(maskStart + (word >> 2)), 0);
            uint bits = uint(mask[word & 3]);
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
        color += AllPointLights(fragPosition, normal, viewDirection, albedoSpec);
    }
#endif

    fragColor = vec4(color, 1.0);
}
