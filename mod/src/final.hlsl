// Replaces the game's final pass (CS 16466b8cac726454, HDR output) when DLSS upscales: the game's pass
// resamples its render-resolution image to the output size and then applies the tone curve, the HUD and
// colour adjustments. Here the image is already at output size (DLSS output), so only the part after the
// resample runs, copied from the game's shader. Bindings are the game's own: t1 HUD (sRGB view), t2 curve,
// cb0 its constants, u0 its output.
Texture2D<float4> gImage : register(t0); // DLSS output, same encoding as the game's t0
Texture2D<float4> gHud : register(t1);
Texture1D<float> gCurve : register(t2);
SamplerState gLinear : register(s0);
#ifdef SDR
RWTexture2D<unorm float4> gOut : register(u0); // SDR variant: game's output is UNORM, sRGB-encoded
#else
RWTexture2D<float4> gOut : register(u0);
#endif

cbuffer FinalConstants : register(b0)
{
    float4 c0, c1, c2, c3;
    uint4 c4;
    float4 c5, c6;
};

float3 Pow(float3 x, float e) { return exp2(log2(x) * e); }

[numthreads(8, 8, 1)]
void main(uint2 id : SV_DispatchThreadID)
{
    float3 e = gImage[id].rgb * c3.x;
    float3 r = float3(gCurve.SampleLevel(gLinear, e.x, 0), gCurve.SampleLevel(gLinear, e.y, 0),
                      gCurve.SampleLevel(gLinear, e.z, 0));
    if (c4.y & 8)
    {
        float4 hud = gHud[id];
        r = r * (1.0 - hud.a * c3.z) + hud.rgb * c3.y;
    }
    if (c4.y & 1)
    {
        // sRGB encode, contrast/brightness, colour-blind simulation/correction (LMS), decode.
        float3 s = (r <= 0.003131) ? r * 12.92 : Pow(abs(r), 0.416667) * 1.055 - 0.055;
        s = (s - 0.5) * (c5.w * 0.112 + 1.0) + 0.5;
        s = s - c5.w * 0.075;
        float L = dot(s, float3(17.882401, 43.516102, 4.119350));
        float M = dot(s, float3(3.455650, 27.155399, 3.867140));
        float S = dot(s, float3(0.029957, 0.184309, 1.467090));
        float4 k = 1.0 - c5;
        float L2 = (M * 2.023440 - S * 2.528100) * c5.x + L * k.x;
        float M2 = (L * 0.494207 + S * 1.248270) * c5.y + M * k.y;
        float S2 = (L * -0.395913 + M * 0.801109) * c5.z + S * k.z;
        float3 sim = M2 * float3(-0.130504, 0.054019, -0.004122) + L2 * float3(0.080944, -0.010249, -0.000365) +
                     S2 * float3(0.116721, -0.113615, 0.693511);
        float3 err = s - sim;
        float3 fix = float3(0.0, err.y + err.x * 0.7, err.z + err.x * 0.7);
        fix = saturate(s + fix);
        s = s * k.w + fix * c5.w;
        s = (s - 0.5) * (c6.y + 1.0) + 0.5;
        s += c5.w * 0.08 + c6.x;
        r = (s <= 0.04045) ? s * 0.077399 : Pow((s + 0.055) * 0.947867, 2.4);
    }
#ifdef SDR
    r = saturate(r);
    gOut[id] = float4((r <= 0.003131) ? r * 12.92 : exp2(log2(r) * 0.416667) * 1.055 - 0.055, 1.0);
#else
    gOut[id] = float4(r * 1.25, 1.0);
#endif
}
