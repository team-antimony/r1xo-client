// r1xo AMD FidelityFX Super Resolution 1.0 (FSR 1.0) - EASU Pass (Direct3D 9 ps_3_0)
// Clean SM3.0 port of AMD FidelityFX FSR 1.0 Edge-Adaptive Spatial Upsampling (MIT License).
//
// Copyright (c) 2021 Advanced Micro Devices, Inc. (algorithm, MIT License)
// Copyright (c) 2026 r1xo contributors (D3D9 ps_3_0 port)
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.

sampler2D sSrc : register(s0);

// con0: (srcW/dstW, srcH/dstH, 0.5*srcW/dstW - 0.5, 0.5*srcH/dstH - 0.5)
// con1: (1/srcW, 1/srcH, 1/srcW, -1/srcH)
// con2: (-1/srcW, 2/srcH, 1/srcW, 2/srcH)
// con3: (0, 4/srcH, dstW, dstH)
// gammaParams: (invGamma, applyGamma, 0, 0)
float4 con0        : register(c0);
float4 con1        : register(c1);
float4 con2        : register(c2);
float4 con3        : register(c3);
float4 gammaParams : register(c4);

float FsrLuma(float3 c)
{
    return 0.5 * c.g + 0.25 * (c.r + c.b);
}

void FsrEasuSet(
    inout float2 dir,
    inout float len,
    float2 pp,
    float biS, float biT, float biU, float biV,
    float lA, float lB, float lC, float lD, float lE)
{
    float w = 0.0;
    if (biS > 0.5) w = (1.0 - pp.x) * (1.0 - pp.y);
    if (biT > 0.5) w = pp.x * (1.0 - pp.y);
    if (biU > 0.5) w = (1.0 - pp.x) * pp.y;
    if (biV > 0.5) w = pp.x * pp.y;

    float dc = lD - lC;
    float cb = lC - lB;
    float lenX = max(abs(dc), abs(cb));
    lenX = rcp(max(lenX, 1.0 / 65536.0));
    float dirX = lD - lB;
    dir.x += dirX * w;
    lenX = saturate(abs(dirX) * lenX);
    lenX *= lenX;
    len += lenX * w;

    float ec = lE - lC;
    float ca = lC - lA;
    float lenY = max(abs(ec), abs(ca));
    lenY = rcp(max(lenY, 1.0 / 65536.0));
    float dirY = lE - lA;
    dir.y += dirY * w;
    lenY = saturate(abs(dirY) * lenY);
    lenY *= lenY;
    len += lenY * w;
}

void FsrEasuTap(
    inout float3 aC,
    inout float aW,
    float2 off,
    float2 dir,
    float2 len,
    float lob,
    float clp,
    float3 c)
{
    float2 v;
    v.x = (off.x * dir.x) + (off.y * dir.y);
    v.y = (off.x * (-dir.y)) + (off.y * dir.x);
    v *= len;
    float d2 = min(dot(v, v), clp);
    // Lanczos2 approximation: ((2/5)*d2 - 1)^2 * ((25/16) - (25/16 - 1)) ...
    float wB = (2.0 / 5.0) * d2 - 1.0;
    float wA = lob * d2 - 1.0;
    wB *= wB;
    wA *= wA;
    wB = (25.0 / 16.0) * wB - (25.0 / 16.0 - 1.0);
    float w = wB * wA;
    aC += c * w;
    aW += w;
}

float4 main(float2 uv : TEXCOORD0) : COLOR0
{
    // Output pixel coordinate in [0..dstW, 0..dstH] -> input pixel coordinate
    float2 ip = uv * con3.zw - 0.5;
    float2 pp = ip * con0.xy + con0.zw;
    float2 fp = floor(pp);
    pp -= fp;

    // Center UV of top-left pixel 'f' in the 2x2 core (f, g, j, k)
    float2 p0 = (fp + 0.5) * con1.xy;
    float2 dx = float2(con1.x, 0.0);
    float2 dy = float2(0.0, con1.y);

    // 12-tap FSR 1.0 footprint:
    //      b c
    //    e f g h
    //    i j k l
    //      n o
    float3 b = tex2D(sSrc, p0 - dy).rgb;
    float3 c = tex2D(sSrc, p0 + dx - dy).rgb;
    float3 e = tex2D(sSrc, p0 - dx).rgb;
    float3 f = tex2D(sSrc, p0).rgb;
    float3 g = tex2D(sSrc, p0 + dx).rgb;
    float3 h = tex2D(sSrc, p0 + 2.0 * dx).rgb;
    float3 i = tex2D(sSrc, p0 - dx + dy).rgb;
    float3 j = tex2D(sSrc, p0 + dy).rgb;
    float3 k = tex2D(sSrc, p0 + dx + dy).rgb;
    float3 l = tex2D(sSrc, p0 + 2.0 * dx + dy).rgb;
    float3 n = tex2D(sSrc, p0 + 2.0 * dy).rgb;
    float3 o = tex2D(sSrc, p0 + dx + 2.0 * dy).rgb;

    float lb = FsrLuma(b);
    float lc = FsrLuma(c);
    float le = FsrLuma(e);
    float lf = FsrLuma(f);
    float lg = FsrLuma(g);
    float lh = FsrLuma(h);
    float li = FsrLuma(i);
    float lj = FsrLuma(j);
    float lk = FsrLuma(k);
    float ll = FsrLuma(l);
    float ln = FsrLuma(n);
    float lo = FsrLuma(o);

    // Accumulate edge direction and anisotropy length over the 2x2 core
    float2 dir = float2(0.0, 0.0);
    float len = 0.0;
    FsrEasuSet(dir, len, pp, 1.0, 0.0, 0.0, 0.0, lb, le, lf, lg, lj);
    FsrEasuSet(dir, len, pp, 0.0, 1.0, 0.0, 0.0, lc, lf, lg, lh, lk);
    FsrEasuSet(dir, len, pp, 0.0, 0.0, 1.0, 0.0, lf, li, lj, lk, ln);
    FsrEasuSet(dir, len, pp, 0.0, 0.0, 0.0, 1.0, lg, lj, lk, ll, lo);

    float2 dir2 = dir * dir;
    float dirR = dir2.x + dir2.y;
    bool zro = dirR < (1.0 / 32768.0);
    dirR = rsqrt(max(dirR, 1.0 / 32768.0));
    dir = zro ? float2(1.0, 0.0) : (dir * dirR);

    len = len * 0.5;
    len *= len;
    float stretch = (dir.x * dir.x + dir.y * dir.y) * rcp(max(abs(dir.x), abs(dir.y)));
    float2 len2 = float2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);
    float lob = 0.5 + ((1.0 / 4.0 - 0.04) - 0.5) * len;
    float clp = rcp(lob);

    // Min/max of the 4 nearest core taps for strict anti-ringing
    float3 min4 = min(min(f, g), min(j, k));
    float3 max4 = max(max(f, g), max(j, k));

    // Directional Lanczos-2 accumulation over all 12 taps
    float3 aC = float3(0.0, 0.0, 0.0);
    float aW = 0.0;
    FsrEasuTap(aC, aW, float2( 0.0, -1.0) - pp, dir, len2, lob, clp, b);
    FsrEasuTap(aC, aW, float2( 1.0, -1.0) - pp, dir, len2, lob, clp, c);
    FsrEasuTap(aC, aW, float2(-1.0,  1.0) - pp, dir, len2, lob, clp, i);
    FsrEasuTap(aC, aW, float2( 0.0,  1.0) - pp, dir, len2, lob, clp, j);
    FsrEasuTap(aC, aW, float2( 0.0,  0.0) - pp, dir, len2, lob, clp, f);
    FsrEasuTap(aC, aW, float2(-1.0,  0.0) - pp, dir, len2, lob, clp, e);
    FsrEasuTap(aC, aW, float2( 1.0,  1.0) - pp, dir, len2, lob, clp, k);
    FsrEasuTap(aC, aW, float2( 2.0,  1.0) - pp, dir, len2, lob, clp, l);
    FsrEasuTap(aC, aW, float2( 2.0,  0.0) - pp, dir, len2, lob, clp, h);
    FsrEasuTap(aC, aW, float2( 1.0,  0.0) - pp, dir, len2, lob, clp, g);
    FsrEasuTap(aC, aW, float2( 1.0,  2.0) - pp, dir, len2, lob, clp, o);
    FsrEasuTap(aC, aW, float2( 0.0,  2.0) - pp, dir, len2, lob, clp, n);

    float3 col = clamp(aC * rcp(max(aW, 1.0e-5)), min4, max4);

    if (gammaParams.y > 0.5)
    {
        col = pow(max(col, 0.0), gammaParams.x);
    }

    return float4(col, 1.0);
}
