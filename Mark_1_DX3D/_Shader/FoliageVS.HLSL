// Instanced grass. Every model is 1 unit tall (root at y = 0, tip at y = 1); each instance places, turns, sizes and
// tints one copy, and the wind bends it more the higher up the blade a vertex is.

cbuffer FrameBuffer : register(b0)
{
    matrix viewMatrix;
    matrix projectionMatrix;
    float3 lightPosition;
    float time;
    float3 cameraPosition;
    float windStrength;     // how far the tips lean (in blade heights)
    float2 windDirection;   // XZ, normalised
    float windSpeed;        // wave speed
    float lodMaxWiden;      // how much wider the kept far instances may get
    float4 interactors[8];          // things pushing the grass aside (the car and its trail): xyz = position, w = radius
    float4 interactorStrength[2];   // 0..1 each, 0 = unused
};

// Per foliage type (FoliageType on the CPU).
cbuffer TypeBuffer : register(b1)
{
    float lodDistance;      // all instances of this type are drawn up to here, then they thin out ...
    float lodMinKeep;       // ... but never below this share
    float fadeEnabled;      // 1 = dithered fade over the visibility margins, 0 = hard cut (done by the CPU cull)
    float typePadding;
    float visibilityBegin;          // 0 = from the camera on
    float visibilityBeginMargin;
    float visibilityEnd;            // 0 = no far limit
    float visibilityEndMargin;
};

struct VertexInputType
{
    float4 position : POSITION;
    float2 tex : TEXCOORD0;
    float3 normal : NORMAL;

    // Per instance.
    float4 rootYaw : TEXCOORD1;     // xyz = root on the ground, w = rotation around Y (radians)
    float4 shape : TEXCOORD2;       // half4: x = height, y = width scale, z = wind phase, w = LOD rank (0..1)
    float4 tintStiff : TEXCOORD3;   // unorm8: rgb = colour multiplier / 2, a = stiffness (0 = rigid, 1 = soft)
};

struct PixelInputType
{
    float4 position : SV_POSITION;
    float2 tex : TEXCOORD0;
    float3 normal : NORMAL;
    float3 lightPos : TEXCOORD1;
    float3 tint : TEXCOORD2;
    float height : TEXCOORD3;       // 0 at the root, 1 at the tip
    float4 rootPosition : TEXCOORD4;    // the root on screen (clip space): where the pixel shader looks up the shadow
    nointerpolation float fade : TEXCOORD5; // 1 = fully there, 0 = gone (dithered away in the pixel shader)
    float gust : TEXCOORD6;                 // how hard the gust is pressing here (0..1): the pixel shader brightens the tips
};

PixelInputType FoliageVertexShader(VertexInputType input)
{
    PixelInputType output;
    float3 root, local, worldPosition, normal, offset;
    float2 perpendicular;
    float s, c, height, distance, fade, keep, widen, along, gust, wave, flutter, lean, bend, size, width, stiffness;

    root = input.rootYaw.xyz;
    height = input.position.y;

    distance = length(root - cameraPosition);

    // Visibility range fade (B8, fade mode Self): over [end - margin, end + margin] the instance dithers out instead
    // of popping. The size stays; the pixel shader drops a growing share of its pixels.
    fade = 1.0f;
    if(fadeEnabled > 0.5f)
    {
        if(visibilityEnd > 0.0f)
        {
            fade *= 1.0f - smoothstep(visibilityEnd - visibilityEndMargin, visibilityEnd + visibilityEndMargin, distance);
        }

        if(visibilityBegin > 0.0f)
        {
            fade *= smoothstep(visibilityBegin - visibilityBeginMargin, visibilityBegin + visibilityBeginMargin, distance);
        }
    }

    // Level of detail (same formula as FoliageKeepShare on the CPU): further away only the instances with a low rank
    // are kept, and those get wider so the field still looks full. Instances near the cut shrink out smoothly.
    keep = 1.0f;
    if(distance > lodDistance)
    {
        keep = max((lodDistance / distance) * (lodDistance / distance), lodMinKeep);
    }

    fade *= saturate((keep - input.shape.w) / max(keep * 0.3f, 0.001f));
    widen = min(rsqrt(keep), lodMaxWiden);

    stiffness = input.tintStiff.a;
    size = input.shape.x;
    width = input.shape.y * widen;

    // Size, then rotation around Y (same as XMMatrixRotationY).
    local = float3(input.position.x * width, input.position.y, input.position.z * width) * size;

    sincos(input.rootYaw.w, s, c);
    local = float3(local.x * c + local.z * s, local.y, -local.x * s + local.z * c);
    normal = float3(input.normal.x * c + input.normal.z * s, input.normal.y, -input.normal.x * s + input.normal.z * c);

    // Wind: slow gusts roll across the field along the wind direction, a faster sway on top, and a little flutter
    // sideways. The root never moves; the bend grows with the square of the height so the blade curves.
    along = dot(root.xz, windDirection);
    gust = sin(time * 0.55f - along * 0.045f) * 0.5f + 0.5f;
    gust = gust * gust;
    wave = sin(time * windSpeed - along * 0.35f + input.shape.z) * 0.65f +
           sin(time * windSpeed * 2.3f - along * 0.8f + input.shape.z * 1.7f) * 0.35f;
    flutter = sin(time * 6.5f + input.shape.z * 3.0f + height * 4.0f) * 0.05f;

    lean = windStrength * (0.25f + 0.75f * gust) + wave * windStrength * (0.3f + 0.4f * gust);
    bend = height * height * stiffness;

    perpendicular = float2(-windDirection.y, windDirection.x);
    offset.xz = (windDirection * lean + perpendicular * flutter * windStrength) * bend;
    offset.y = -dot(offset.xz, offset.xz) * 0.5f;          // keep the blade roughly its length while it leans

    worldPosition = root + local + offset * size;

    // Pushed aside: every interactor near the root bends the blade away from it and flattens it (the higher up the
    // blade, the more). Strongest when the root is right under the interactor.
    {
        float2 away = float2(0.0f, 0.0f);
        float press = 0.0f;
        int i;

        [unroll]
        for(i=0; i<8; i++)
        {
            float strength = interactorStrength[i / 4][i % 4];
            float2 delta = root.xz - interactors[i].xz;
            float reach = length(delta);
            float push = saturate(1.0f - reach / interactors[i].w) * strength * step(abs(root.y - interactors[i].y), 2.5f);

            away += (delta / max(reach, 0.05f)) * push;
            press = max(press, push);
        }

        if(press > 0.0f)
        {
            float2 direction = away / max(length(away), 0.001f);
            float lift = height * size;

            worldPosition.xz += direction * lift * press * 0.95f;
            worldPosition.y -= lift * press * 0.7f;
        }
    }

    output.position = mul(float4(worldPosition, 1.0f), viewMatrix);
    output.position = mul(output.position, projectionMatrix);

    // The root sits on the ground, so the shadow pass has the ground's shadow there. (A texture read per vertex is
    // the expensive part of this shader; per pixel it is cheap, so the pixel shader reads it.)
    output.rootPosition = mul(float4(root, 1.0f), viewMatrix);
    output.rootPosition = mul(output.rootPosition, projectionMatrix);

    output.tex = input.tex;

    // Thin two-sided blades light badly with their own normals; lean them toward "up" so grass shades like the
    // ground it stands on.
    output.normal = normalize(lerp(normalize(normal), float3(0.0f, 1.0f, 0.0f), 0.65f));

    output.lightPos = normalize(lightPosition - worldPosition);
    output.tint = input.tintStiff.rgb * 2.0f;
    output.fade = fade;
    output.gust = gust;
    output.height = height;

    return output;
}
