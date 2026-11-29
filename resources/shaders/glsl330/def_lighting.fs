#version 330

in vec2 fragTexCoord;
#ifdef FORWARD_PASS
in vec3 fragPosition;
in vec3 fragNormal;
uniform sampler2D texture0;
#else
uniform sampler2D gPosition;
uniform sampler2D gNormal;
uniform sampler2D gAlbedo;
uniform sampler2D gDepth;
uniform int writeDepth;
uniform int displayMode;   // 0 position, 1 normal, 2 albedo, 3 shaded, 5 shadow only
#endif

const int LIGHT_COUNT = 100;
uniform vec3 lightPositions[LIGHT_COUNT];
uniform vec3 lightColors[LIGHT_COUNT];
uniform vec3 viewPosition;

// Directional "sun" light with a PCF shadow map (rendered by LitDepthRenderPass)
uniform int sunEnabled;
uniform int shadowEnabled;
uniform vec3 sunDirection;       // Direction the light travels, from light toward its target
uniform vec3 sunColor;
uniform mat4 lightVP;            // Exact view-projection used to render the shadow map
uniform sampler2D shadowMap;
uniform int shadowMapResolution;

out vec4 fragColor;

// Returns 1.0 when fully lit by the sun, 0.0 when fully shadowed.
float SunVisibility(vec3 position, vec3 normal, vec3 toLight)
{
    if (shadowEnabled == 0) return 1.0;

    float NdotL = clamp(dot(normal, toLight), 0.0, 1.0);
    // Normal offset: look up a point slightly off the surface to avoid shadow acne.
    vec4 lightSpace = lightVP*vec4(position + normal*0.02, 1.0);
    vec3 coords = lightSpace.xyz/lightSpace.w*0.5 + 0.5;
    // Outside the shadow map is treated as lit.
    if (coords.z > 1.0 || coords.x < 0.0 || coords.x > 1.0 || coords.y < 0.0 || coords.y > 1.0)
        return 1.0;

    // Slope-scaled depth bias, larger where the surface grazes the light.
    float bias = max(0.0015*(1.0 - NdotL), 0.0003);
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
    return lit/9.0;
}

void main()
{
#ifdef FORWARD_PASS
    vec3 normal = normalize(fragNormal);
    vec4 albedoSpec = vec4(texture(texture0, fragTexCoord).rgb, 0.5);
#else
    gl_FragDepth = writeDepth != 0 ? texture(gDepth, fragTexCoord).r : 0.0;
    vec4 albedoSpec = texture(gAlbedo, fragTexCoord);
    if (albedoSpec.a == 0.0)
    {
        fragColor = vec4(vec3(13.0, 15.0, 20.0)/255.0, 1.0);
        return;
    }
    vec3 fragPosition = texture(gPosition, fragTexCoord).rgb;
    vec3 normal = normalize(texture(gNormal, fragTexCoord).rgb);
    if (displayMode < 3)
    {
        vec3 debugColor = displayMode == 0 ? fragPosition/14.0 + 0.5 :
                          displayMode == 1 ? normal*0.5 + 0.5 : albedoSpec.rgb;
        fragColor = vec4(debugColor, 1.0);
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

    for (int i = 0; i < LIGHT_COUNT; ++i)
    {
        vec3 lightVector = lightPositions[i] - fragPosition;
        float distanceSquared = dot(lightVector, lightVector);
        if (distanceSquared >= 9.0) continue;
        vec3 lightDirection = lightVector*inversesqrt(max(distanceSquared, 0.0001));
        float diffuseAmount = max(dot(normal, lightDirection), 0.0);
        vec3 halfwayDirection = normalize(lightDirection + viewDirection);
        float specularAmount = pow(max(dot(normal, halfwayDirection), 0.0), 32.0)*albedoSpec.a;
        float fade = 1.0 - distanceSquared/9.0;
        color += (diffuseAmount*albedoSpec.rgb + specularAmount)*lightColors[i]*fade*fade*0.65;
    }

    fragColor = vec4(color, 1.0);
}
