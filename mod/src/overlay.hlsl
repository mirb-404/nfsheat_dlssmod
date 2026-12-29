// Draws the mod's menu / notices: an opaque panel with a text grid, written straight into the game's
// final output (no blending, so the output never has to be read).
cbuffer Overlay : register(b0)
{
    uint2 gOrigin; // top-left of the panel in output pixels
    uint gCols;
    uint gRows;
    float gWhite;  // output value for white (HDR: paper white, SDR: 1)
    float3 gPad;
};
Buffer<uint> gText : register(t0);     // char | colour << 8, gCols * gRows
Texture2D<float> gFont : register(t1); // 12x24 cells, ASCII 32..126 side by side
RWTexture2D<float4> gOut : register(u0);

static const uint kCW = 12, kCH = 24, kMargin = 12;

float3 Palette(uint c)
{
    if (c == 1) return float3(0.62, 0.64, 0.68); // grey
    if (c == 2) return float3(0.46, 0.88, 0.46); // green
    if (c == 3) return float3(1.00, 0.84, 0.36); // yellow
    if (c == 4) return float3(0.40, 0.85, 1.00); // cyan
    return float3(0.95, 0.95, 0.95);             // white
}

[numthreads(8, 8, 1)]
void main(uint2 p : SV_DispatchThreadID)
{
    uint w = gCols * kCW + 2 * kMargin, h = gRows * kCH + 2 * kMargin;
    if (p.x >= w || p.y >= h)
        return;
    float3 c = float3(0.035, 0.04, 0.05);
    if (p.x < 2 || p.y < 2 || p.x >= w - 2 || p.y >= h - 2)
        c = float3(0.40, 0.85, 1.00) * 0.6;
    int2 q = int2(p) - int(kMargin);
    if (q.x >= 0 && q.y >= 0 && q.x < int(gCols * kCW) && q.y < int(gRows * kCH))
    {
        uint v = gText[(q.y / kCH) * gCols + q.x / kCW];
        uint ch = v & 255;
        if (ch > 32 && ch < 127)
        {
            float cov = gFont[uint2((ch - 32) * kCW + q.x % kCW, q.y % kCH)];
            c = lerp(c, Palette(v >> 8), cov);
        }
    }
    gOut[gOrigin + p] = float4(c * gWhite, 1.0);
}
