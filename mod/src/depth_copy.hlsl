// Copies the game's depth (R32G8X24 typeless, read through its R32_FLOAT_X8X24 view) into an
// R32_FLOAT texture, a format DLSS reads without guessing. Out-of-range threads write nothing.
Texture2D<float> gDepth : register(t0);
RWTexture2D<float> gOut : register(u0);

[numthreads(8, 8, 1)]
void main(uint2 id : SV_DispatchThreadID)
{
    gOut[id] = gDepth[id];
}
