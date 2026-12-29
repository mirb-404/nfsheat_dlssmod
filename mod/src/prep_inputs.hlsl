// Prepares the game's TAA inputs for DLSS, one thread per pixel:
//  - depth (R32G8X24 typeless, read through its R32_FLOAT_X8X24 view) -> R32_FLOAT
//  - velocity -> R16G16_FLOAT, colour -> R16G16B16A16_FLOAT, with NaN/Inf and negative colour
//    removed. The game's TAA does the same clean-up (max(c, 0) and an f16 round trip); without it a
//    single bad pixel makes DLSS draw a white block.
// Out-of-range threads write nothing.
Texture2D<float> gDepth : register(t0);
Texture2D<float2> gVelocity : register(t1);
Texture2D<float4> gColor : register(t2);
RWTexture2D<float> gOutDepth : register(u0);
RWTexture2D<float2> gOutVelocity : register(u1);
RWTexture2D<float4> gOutColor : register(u2);
cbuffer Prep : register(b0)
{
    float gColorMax; // brightest allowed colour channel (scaled down keeping hue); <= 0: no extra cap
    float3 gPad;
};

static const float kHalfMax = 65504.0;

float Clean(float v, float lo)
{
    // NaN fails every comparison, so it ends up as `lo`.
    return (v >= lo && v <= kHalfMax) ? v : (v > kHalfMax ? kHalfMax : lo);
}

[numthreads(8, 8, 1)]
void main(uint2 id : SV_DispatchThreadID)
{
    float d = gDepth[id];
    gOutDepth[id] = (d >= 0.0 && d <= 1.0) ? d : 0.0;

    float2 v = gVelocity[id];
    // Motion is an NDC delta; anything past two screen widths only means "came from off screen".
    gOutVelocity[id] = clamp(float2(Clean(v.x, -kHalfMax), Clean(v.y, -kHalfMax)), -4.0, 4.0);

    float4 c = gColor[id];
    c = float4(Clean(c.r, 0.0), Clean(c.g, 0.0), Clean(c.b, 0.0), Clean(c.a, 0.0));
    float m = max(c.r, max(c.g, c.b));
    if (gColorMax > 0.0 && m > gColorMax)
        c.rgb *= gColorMax / m;
    gOutColor[id] = c;
}
