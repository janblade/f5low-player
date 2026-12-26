// The network of AiNetwork.h and what follows it (AiUpscale.cpp). Compiled with the player, since it takes seconds: FIRST the
// layer from brightness to 8 features, MIDDLE those after it, SUM the one that adds the first layer's, LAST the one to
// the four pixels.
// Features lie four to a texel, a picture's pixel being two texels side by side. Around the picture its outermost pixels
// go on; with nothing there the network would draw a frame.
#ifdef FIRST
#define IN 1
#else
#define IN 2
#endif
#ifdef LAST
#define OUT 1
#else
#define OUT 2
#endif

cbuffer W : register(b0) { float4 weight[OUT * IN * 9 * 4]; float4 bias[OUT]; };
cbuffer S : register(b1) { uint2 size; };
Texture2D<float4> In : register(t0);
Texture2D<float4> First : register(t1); // the first layer's features; together(): the brightness
RWTexture2D<float4> Out : register(u0);

groupshared float4 seen[IN * 100]; // the 8x8 pixels of the group and one around them

[numthreads(8, 8, 1)]
void network(uint2 id : SV_DispatchThreadID, uint2 at : SV_GroupThreadID, uint index : SV_GroupIndex, uint2 group : SV_GroupID)
{
    for (uint k = index; k < IN * 100; k += 64)
    {
        const uint cell = k / IN, part = k % IN;
        const int2 pixel = clamp(int2(group * 8 + uint2(cell % 10, cell / 10)) - 1, 0, int2(size) - 1);
#ifdef FIRST
        seen[k] = float4(dot(In.Load(int3(pixel, 0)).rgb, float3(0.2126, 0.7152, 0.0722)), 0, 0, 0);
#else
        seen[k] = In.Load(int3(pixel.x * 2 + part, pixel.y, 0));
#endif
    }
    GroupMemoryBarrierWithGroupSync();
    if (any(id >= size))
        return;
    [unroll] for (uint o = 0; o < OUT; ++o)
    {
        float4 sum = bias[o];
        [unroll] for (uint tap = 0; tap < 9; ++tap)
            [unroll] for (uint i = 0; i < IN; ++i)
            {
                const float4 v = seen[((at.y + tap / 3) * 10 + at.x + tap % 3) * IN + i];
                const uint w = ((o * 9 + tap) * IN + i) * 4;
                sum += v.x * weight[w];
#ifndef FIRST
                sum += v.y * weight[w + 1];
                sum += v.z * weight[w + 2];
                sum += v.w * weight[w + 3];
#endif
            }
        const uint2 to = uint2(id.x * OUT + o, id.y);
#ifdef MIDDLE
        sum = max(sum, 0);
#endif
#ifdef SUM
        sum += First.Load(int3(to, 0));
#endif
        Out[to] = sum;
    }
}

// Twice the size: the colours by a cubic curve (Catmull-Rom), the brightness from the network's four values per pixel.
[numthreads(8, 8, 1)]
void together(uint2 id : SV_DispatchThreadID)
{
    if (any(id >= size * 2))
        return;
    const float near[4] = { -0.0703125, 0.8671875, 0.2265625, -0.0234375 }; // a quarter of a pixel past the second
    const uint2 half2 = id & 1;
    const int2 from = int2(id / 2) - 2 + int2(half2); // the first of the four
    float3 color = 0;
    [unroll] for (int y = 0; y < 4; ++y)
        [unroll] for (int x = 0; x < 4; ++x)
            color += In.Load(int3(clamp(from + int2(x, y), 0, int2(size) - 1), 0)).rgb *
                     (near[half2.x ? x : 3 - x] * near[half2.y ? y : 3 - y]);
    const float luma = saturate(First.Load(int3(id / 2, 0))[half2.y * 2 + half2.x]);
    Out[id] = float4(saturate(color + luma - dot(color, float3(0.2126, 0.7152, 0.0722))), 1);
}
