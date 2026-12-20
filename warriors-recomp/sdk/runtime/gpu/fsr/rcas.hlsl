// AMD FidelityFX Super Resolution 1.0 — RCAS pass (MIT). Headers: ffx_a.h / ffx_fsr1.h
// Runs on a viewport-sized intermediate and writes the destination at the centered output viewport.
cbuffer B : register(b1) {
    uint4 const0;   // FsrRcasCon: sharpness
    float4 opts;    // x = apply gamma lut, yz = destination viewport origin in output pixels
    uint4 srcsize;  // xy = input (pre-RCAS) size in pixels
};

Texture2D InputTexture : register(t0);
Texture2D lut : register(t1);
SamplerState ps : register(s1);

#define A_GPU 1
#define A_HLSL 1
#include "ffx_a.h"
#define FSR_RCAS_F 1
// Edge pixels read their own border texel instead of the zero an out-of-range Load would return, so sharpening
// never darkens the frame edge. Coordinates are local to the viewport, matching the source intermediate.
AF4 FsrRcasLoadF(ASU2 p) {
    int2 q = min(max(int2(p), int2(0, 0)), int2(srcsize.xy) - 1);
    return InputTexture.Load(int3(q, 0));
}
void FsrRcasInputF(inout AF1 r, inout AF1 g, inout AF1 b) {}
#include "ffx_fsr1.h"

struct O {
    float4 p : SV_Position;
};

O vs(uint id : SV_VertexID) {
    O o;
    float2 t = float2((id << 1) & 2, id & 2);
    o.p = float4(t * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}

float4 psmain(O i) : SV_Target {
    AF1 r, g, b;
    int2 local = max(int2(i.p.xy - opts.yz), int2(0, 0));
    FsrRcasF(r, g, b, AU2(local), const0);
    float3 c = float3(r, g, b);
    if (opts.x > 0)
        c = float3(lut.Sample(ps, float2(c.r, 0.5)).r, lut.Sample(ps, float2(c.g, 0.5)).g,
                   lut.Sample(ps, float2(c.b, 0.5)).b);
    return float4(c, 1);
}
