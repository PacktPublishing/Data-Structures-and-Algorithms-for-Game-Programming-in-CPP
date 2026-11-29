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
uniform int displayMode;
#endif

const int LIGHT_COUNT = 100;
uniform vec3 lightPositions[LIGHT_COUNT];
uniform vec3 lightColors[LIGHT_COUNT];
uniform vec3 viewPosition;
out vec4 fragColor;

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
