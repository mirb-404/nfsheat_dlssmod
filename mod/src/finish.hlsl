// Writes the DLSS result into the game's TAA output the way the game's TAA does:
// alpha = red (the TAA shader stores red in alpha), colour clamped to [0, 64520].
Texture2D<float4> gIn : register(t0);
RWTexture2D<float4> gOut : register(u0);

[numthreads(8, 8, 1)]
void main(uint2 id : SV_DispatchThreadID)
{
    float3 c = clamp(gIn[id].rgb, 0.0, 64520.0);
    gOut[id] = float4(c, c.r);
}
