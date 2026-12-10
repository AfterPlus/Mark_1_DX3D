Texture2D shaderTexture : register(t0);
Texture2D shadowTexture : register(t1);
SamplerState SampleTypeClamp : register(s0);
SamplerState SampleTypeWrap : register(s1);

cbuffer LightBuffer : register(b0)
{
    float4 ambientColor;
    float4 diffuseColor;
};

struct PixelInputType
{
    float4 position : SV_POSITION;
    float2 tex : TEXCOORD0;
    float3 normal : NORMAL;
    float3 lightPos : TEXCOORD1;
    float3 tint : TEXCOORD2;
    float height : TEXCOORD3;
    float4 rootPosition : TEXCOORD4;
    nointerpolation float fade : TEXCOORD5;
    float gust : TEXCOORD6;
};

// Ordered 4x4 Bayer thresholds: a fading instance loses its pixels in a fixed screen pattern, so it stays in the opaque
// pass (no sorting) and still fades smoothly (B8).
static const float bayer4x4[16] =
{
     0.0f / 16.0f,  8.0f / 16.0f,  2.0f / 16.0f, 10.0f / 16.0f,
    12.0f / 16.0f,  4.0f / 16.0f, 14.0f / 16.0f,  6.0f / 16.0f,
     3.0f / 16.0f, 11.0f / 16.0f,  1.0f / 16.0f,  9.0f / 16.0f,
    15.0f / 16.0f,  7.0f / 16.0f, 13.0f / 16.0f,  5.0f / 16.0f
};

float4 FoliagePixelShader(PixelInputType input) : SV_TARGET
{
    float4 textureColor, color;
    float2 projectTexCoord;
    float lightIntensity, alpha, shadowValue;

    // Dithered fade: drop this pixel when the instance's fade is below the pattern's threshold here.
    {
        uint2 cell = uint2(input.position.xy) & 3;
        clip(input.fade - bayer4x4[cell.y * 4 + cell.x] - 0.001f);
    }

    textureColor = shaderTexture.Sample(SampleTypeWrap, input.tex);

    // Cut-out. With MSAA on, alpha-to-coverage turns alpha into the share of samples covered; sharpening it to about
    // one pixel of falloff keeps the blade edges crisp but smooth at every distance.
    alpha = (textureColor.a - 0.5f) / max(fwidth(textureColor.a), 0.0001f) + 0.5f;
    clip(alpha - 0.01f);

    // Same light as the rest of the scene: ambient + diffuse from the shadow light.
    lightIntensity = saturate(dot(normalize(input.normal), input.lightPos));

    // The black-and-white shadow pass at the root, so a tuft is as dark as the ground it stands on.
    projectTexCoord.x =  input.rootPosition.x / input.rootPosition.w / 2.0f + 0.5f;
    projectTexCoord.y = -input.rootPosition.y / input.rootPosition.w / 2.0f + 0.5f;
    shadowValue = shadowTexture.Sample(SampleTypeClamp, projectTexCoord).r;

    // Same formula as SoftShadowPS, so grass and ground match.
    color = saturate(ambientColor + diffuseColor * lightIntensity) * shadowValue;

    // Darker at the root (the blades shade each other), a touch brighter at the tips.
    color.rgb *= textureColor.rgb * input.tint * lerp(0.55f, 1.1f, saturate(input.height));

    // Gusts rolling across the field: the bent-over tips catch the light (the paler undersides show), so waves of
    // brighter grass travel with the wind.
    color.rgb *= 1.0f + 0.35f * (input.gust - 0.3f) * saturate(input.height);
    color.a = saturate(alpha);

    return color;
}
