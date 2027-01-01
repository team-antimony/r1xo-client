// r1xo AMD FidelityFX Super Resolution 1.0 (FSR 1.0) - RCAS Pass (Direct3D 9 ps_3_0)
// Clean SM3.0 port of AMD FidelityFX FSR 1.0 Robust Contrast-Adaptive Sharpening (MIT License).
//
// Copyright (c) 2021 Advanced Micro Devices, Inc. (algorithm, MIT License)
// Copyright (c) 2026 r1xo contributors (D3D9 ps_3_0 port)

sampler2D sSrc : register(s0);

// rcasCon: (sharpnessExp2, 1/dstW, 1/dstH, invGamma)
// rcasFlags: (applyGamma, 0, 0, 0)
float4 rcasCon   : register(c0);
float4 rcasFlags : register(c1);

static const float FSR_RCAS_LIMIT = (0.25 - (1.0 / 16.0));

float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    float2 dx = float2(rcasCon.y, 0.0);
    float2 dy = float2(0.0, rcasCon.z);

    // 5-tap cross footprint:
    //     b
    //   d e f
    //     h
    float3 b = tex2D(sSrc, uv - dy).rgb;
    float3 d = tex2D(sSrc, uv - dx).rgb;
    float3 e = tex2D(sSrc, uv).rgb;
    float3 f = tex2D(sSrc, uv + dx).rgb;
    float3 h = tex2D(sSrc, uv + dy).rgb;

    float bL = b.b * 0.5 + (b.r * 0.5 + b.g);
    float dL = d.b * 0.5 + (d.r * 0.5 + d.g);
    float eL = e.b * 0.5 + (e.r * 0.5 + e.g);
    float fL = f.b * 0.5 + (f.r * 0.5 + f.g);
    float hL = h.b * 0.5 + (h.r * 0.5 + h.g);

    // Noise detection
    float nz = 0.25 * (bL + dL + fL + hL) - eL;
    float mnL = min(min(bL, dL), min(fL, hL));
    float mxL = max(max(bL, dL), max(fL, hL));
    nz = saturate(abs(nz) * rcp(max(max(mxL, eL) - min(mnL, eL), 1.0e-5)));
    nz = -0.5 * nz + 1.0;

    // Min and max of ring
    float3 mn4 = min(min(b, d), min(f, h));
    float3 mx4 = max(max(b, d), max(f, h));

    // Limiters per channel to avoid ringing/clipping
    float3 hitMin = mn4 * rcp(max(4.0 * mx4, 1.0e-5));
    float3 hitMax = (1.0 - mx4) * rcp(min(4.0 * mn4 - 4.0, -1.0e-5));
    float3 lobeRGB = max(-hitMin, hitMax);

    float lobe = max(-FSR_RCAS_LIMIT, min(max(lobeRGB.r, max(lobeRGB.g, lobeRGB.b)), 0.0)) * rcasCon.x;

    // Apply noise suppression
    lobe *= nz;

    // Resolve sharpened pixel
    float rcpL = rcp(4.0 * lobe + 1.0);
    float3 col = saturate((lobe * (b + d + f + h) + e) * rcpL);

    if (rcasFlags.x > 0.5)
    {
        col = pow(max(col, 0.0), rcasCon.w);
    }

    return float4(col, 1.0);
}
