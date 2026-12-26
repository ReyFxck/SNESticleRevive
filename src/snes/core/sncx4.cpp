/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Implements sncx4 behavior for the SNES emulation core.
 */

/*
 * sncx4.cpp - CX4 (Capcom/Hitachi HG51B169) coprocessor HLE
 *
 * Implementacao clean-room a partir do comportamento documentado do chip.
 * Veja sncx4.h para a descricao geral.
 *
 * Mapa de C4RAM (offsets a partir de $6000):
 *   $0000-$05FF  buffers de trabalho / OAM-to-be
 *   $0600-...    dados de origem (sprites/vertices) carregados por DMA
 *   $1F40-$1F5E  registradores de I/O ($7F40-$7F5E)
 *     $1F47  escrita -> dispara DMA ROM->C4RAM
 *     $1F4D  modo de sprite (para o comando 0x00)
 *     $1F4F  escrita -> dispara um comando
 *     $1F5E  leitura -> sempre 0 (status "pronto")
 *
 * Notas de bit-exatidao:
 *   - SAR16/SAR32/SAR64 do snes9x sao deslocamentos ARITMETICOS que NAO
 *     truncam o operando; portanto usamos ">>" direto com o tipo certo.
 *   - C4CosTable[i] == C4SinTable[(i+128) & 0x1FF] (cos = sin deslocado de
 *     90 graus); derivamos o cosseno da tabela de seno.
 *   - A tabela de seno e uma constante matematica; os comandos de
 *     angulo e normalizacao usam a formula HLE, sem truncar passos intermediarios.
 */

#include "types.h"
#include "sncx4.h"

#include <string.h>
#include <math.h>

// Tabelas numericas (dados factuais)

// seno em ponto fixo Q15: C4SinTable[i] = round(32767 * sin(2*pi*i/512))
static const Int16 C4SinTable[512] =
{
       0,    402,    804,   1206,   1607,   2009,   2410,   2811,
    3211,   3611,   4011,   4409,   4808,   5205,   5602,   5997,
    6392,   6786,   7179,   7571,   7961,   8351,   8739,   9126,
    9512,   9896,  10278,  10659,  11039,  11416,  11793,  12167,
   12539,  12910,  13278,  13645,  14010,  14372,  14732,  15090,
   15446,  15800,  16151,  16499,  16846,  17189,  17530,  17869,
   18204,  18537,  18868,  19195,  19519,  19841,  20159,  20475,
   20787,  21097,  21403,  21706,  22005,  22301,  22594,  22884,
   23170,  23453,  23732,  24007,  24279,  24547,  24812,  25073,
   25330,  25583,  25832,  26077,  26319,  26557,  26790,  27020,
   27245,  27466,  27684,  27897,  28106,  28310,  28511,  28707,
   28898,  29086,  29269,  29447,  29621,  29791,  29956,  30117,
   30273,  30425,  30572,  30714,  30852,  30985,  31114,  31237,
   31357,  31471,  31581,  31685,  31785,  31881,  31971,  32057,
   32138,  32214,  32285,  32351,  32413,  32469,  32521,  32568,
   32610,  32647,  32679,  32706,  32728,  32745,  32758,  32765,
   32767,  32765,  32758,  32745,  32728,  32706,  32679,  32647,
   32610,  32568,  32521,  32469,  32413,  32351,  32285,  32214,
   32138,  32057,  31971,  31881,  31785,  31685,  31581,  31471,
   31357,  31237,  31114,  30985,  30852,  30714,  30572,  30425,
   30273,  30117,  29956,  29791,  29621,  29447,  29269,  29086,
   28898,  28707,  28511,  28310,  28106,  27897,  27684,  27466,
   27245,  27020,  26790,  26557,  26319,  26077,  25832,  25583,
   25330,  25073,  24812,  24547,  24279,  24007,  23732,  23453,
   23170,  22884,  22594,  22301,  22005,  21706,  21403,  21097,
   20787,  20475,  20159,  19841,  19519,  19195,  18868,  18537,
   18204,  17869,  17530,  17189,  16846,  16499,  16151,  15800,
   15446,  15090,  14732,  14372,  14010,  13645,  13278,  12910,
   12539,  12167,  11793,  11416,  11039,  10659,  10278,   9896,
    9512,   9126,   8739,   8351,   7961,   7571,   7179,   6786,
    6392,   5997,   5602,   5205,   4808,   4409,   4011,   3611,
    3211,   2811,   2410,   2009,   1607,   1206,    804,    402,
       0,   -402,   -804,  -1206,  -1607,  -2009,  -2410,  -2811,
   -3211,  -3611,  -4011,  -4409,  -4808,  -5205,  -5602,  -5997,
   -6392,  -6786,  -7179,  -7571,  -7961,  -8351,  -8739,  -9126,
   -9512,  -9896, -10278, -10659, -11039, -11416, -11793, -12167,
  -12539, -12910, -13278, -13645, -14010, -14372, -14732, -15090,
  -15446, -15800, -16151, -16499, -16846, -17189, -17530, -17869,
  -18204, -18537, -18868, -19195, -19519, -19841, -20159, -20475,
  -20787, -21097, -21403, -21706, -22005, -22301, -22594, -22884,
  -23170, -23453, -23732, -24007, -24279, -24547, -24812, -25073,
  -25330, -25583, -25832, -26077, -26319, -26557, -26790, -27020,
  -27245, -27466, -27684, -27897, -28106, -28310, -28511, -28707,
  -28898, -29086, -29269, -29447, -29621, -29791, -29956, -30117,
  -30273, -30425, -30572, -30714, -30852, -30985, -31114, -31237,
  -31357, -31471, -31581, -31685, -31785, -31881, -31971, -32057,
  -32138, -32214, -32285, -32351, -32413, -32469, -32521, -32568,
  -32610, -32647, -32679, -32706, -32728, -32745, -32758, -32765,
  -32767, -32765, -32758, -32745, -32728, -32706, -32679, -32647,
  -32610, -32568, -32521, -32469, -32413, -32351, -32285, -32214,
  -32138, -32057, -31971, -31881, -31785, -31685, -31581, -31471,
  -31357, -31237, -31114, -30985, -30852, -30714, -30572, -30425,
  -30273, -30117, -29956, -29791, -29621, -29447, -29269, -29086,
  -28898, -28707, -28511, -28310, -28106, -27897, -27684, -27466,
  -27245, -27020, -26790, -26557, -26319, -26077, -25832, -25583,
  -25330, -25073, -24812, -24547, -24279, -24007, -23732, -23453,
  -23170, -22884, -22594, -22301, -22005, -21706, -21403, -21097,
  -20787, -20475, -20159, -19841, -19519, -19195, -18868, -18537,
  -18204, -17869, -17530, -17189, -16846, -16499, -16151, -15800,
  -15446, -15090, -14732, -14372, -14010, -13645, -13278, -12910,
  -12539, -12167, -11793, -11416, -11039, -10659, -10278,  -9896,
   -9512,  -9126,  -8739,  -8351,  -7961,  -7571,  -7179,  -6786,
   -6392,  -5997,  -5602,  -5205,  -4808,  -4409,  -4011,  -3611,
   -3211,  -2811,  -2410,  -2009,  -1607,  -1206,   -804,   -402
};

// padrao de teste do comando 0x5c (12 entradas de 4 bytes)
static const Uint8 C4TestPattern[12 * 4] =
{
   0x00, 0x00, 0x00, 0xff,
   0xff, 0xff, 0x00, 0xff,
   0x00, 0x00, 0x00, 0xff,
   0xff, 0xff, 0x00, 0x00,
   0xff, 0xff, 0x00, 0x00,
   0x80, 0xff, 0xff, 0x7f,
   0x00, 0x80, 0x00, 0xff,
   0x7f, 0x00, 0xff, 0x7f,
   0xff, 0x7f, 0xff, 0xff,
   0x00, 0x00, 0x01, 0xff,
   0xff, 0xfe, 0x00, 0x01,
   0x00, 0xff, 0xfe, 0x00
};

// cosseno derivado da tabela de seno: cos(i) = sin(i + 90 graus)
static inline Int16 cx4_sin(Int32 i) { return C4SinTable[i & 0x1FF]; }
static inline Int16 cx4_cos(Int32 i) { return C4SinTable[(i + 128) & 0x1FF]; }

#define CX4_ABS(x) ((x) < 0 ? -(x) : (x))

// Construcao / reset

SNCX4::SNCX4()
{
    m_pReadMem = NULL;
    m_pReadCtx = NULL;
    Reset();
}

void SNCX4::Reset()
{
    memset(m_Ram, 0, sizeof(m_Ram));
    C4WFXVal = C4WFYVal = C4WFZVal = 0;
    C4WFX2Val = C4WFY2Val = C4WFDist = C4WFScale = 0;
    C41FXVal = C41FYVal = C41FDist = 0;
}

void SNCX4::SaveState(Uint8 *out) const
{
    memcpy(out, "CX4\1", 4);
    memcpy(out + 4, m_Ram, sizeof(m_Ram));
}

bool SNCX4::ValidateState(const Uint8 *in) const
{
    return memcmp(in, "CX4\1", 4) == 0;
}

bool SNCX4::RestoreState(const Uint8 *in)
{
    if (!ValidateState(in)) return false;
    memcpy(m_Ram, in + 4, sizeof(m_Ram));
    return true;
}

// Nucleo matematico

// Angles are in 1/128 turns in all wireframe commands. No interpolated
// sine is needed: the table already has four entries per input step.
// Exact cardinal rotations also avoid Q15 attenuation at zero degrees.
static inline void RotatePair(Int32 &a, Int32 &b, Int32 angle)
{
    const Int32 idx = (angle * 4) & 511;
    if (idx == 0) return;
    const Int32 oldA = a;
    if (idx == 128) { a = -b; b = oldA; return; }
    if (idx == 256) { a = -a; b = -b; return; }
    if (idx == 384) { a = b; b = -oldA; return; }
    const Int32 c = cx4_cos(idx), sn = cx4_sin(idx);
    // Inputs originate in signed 16-bit coordinates, and rotations
    // preserve their norm (< 57K); Q15 products and sums fit in Int32.
    a = (oldA * c - b * sn) >> 15;
    b = (oldA * sn + b * c) >> 15;
}

// ceil(tan(k*pi/256) * 2^40), k=1..63. Binary-search the octant
// without atan/libm in the EE hot path. The regression tests exhaust every
// 16-bit denominator on both sides of every threshold (Q32 was too coarse).
static const Uint64 AngleThresholds[63] = {
    0x032449c090ULL, 0x0648d1891fULL, 0x096dd574d1ULL, 0x0c9393c51eULL,
    0x0fba4af520ULL, 0x12e239cd00ULL, 0x160b9f7598ULL, 0x1936bb8c5cULL,
    0x1c63ce3780ULL, 0x1f93183a8eULL, 0x22c4db0b53ULL, 0x25f958e74dULL,
    0x2930d4e99fULL, 0x2c6b93219dULL, 0x2fa9d8a9f7ULL, 0x32ebebc0abULL,
    0x363213dfb2ULL, 0x397c99d697ULL, 0x3ccbc7e4faULL, 0x401fe9d619ULL,
    0x43794d1d7dULL, 0x46d840f4d7ULL, 0x4a3d167b2cULL, 0x4da820d572ULL,
    0x5119b550afULL, 0x54922b85c1ULL, 0x5811dd7eedULL, 0x5b9927df5fULL,
    0x5f286a0cb5ULL, 0x62c0065ad0ULL, 0x6660623a06ULL, 0x6a09e667f4ULL,
    0x6dbcff2319ULL, 0x717a1c617aULL, 0x7541b20a8cULL, 0x791438349dULL,
    0x7cf22b6618ULL, 0x80dc0cdad4ULL, 0x84d262cde9ULL, 0x88d5b8c842ULL,
    0x8ce69ff473ULL, 0x9105af7824ULL, 0x953384d3a8ULL, 0x9970c44824ULL,
    0x9dbe1944f7ULL, 0xa21c36dce8ULL, 0xa68bd843daULL, 0xab0dc155c0ULL,
    0xafa2bf27a5ULL, 0xb44ba8a3a9ULL, 0xb9095f310eULL, 0xbddccf694dULL,
    0xc2c6f1db8cULL, 0xc7c8cbdfc3ULL, 0xcce3707b1bULL, 0xd218015722ULL,
    0xd767afcdd2ULL, 0xdcd3be0c61ULL, 0xe25d804f3cULL, 0xe8065e39c3ULL,
    0xedcfd44caaULL, 0xf3bb757e49ULL, 0xf9caecf872ULL,
};

static Int32 FirstOctantAngle(Uint32 small, Uint32 large)
{
    const Uint64 numerator = (Uint64)small << 40;
    unsigned lo = 0, hi = 63;
    while (lo < hi)
    {
        const unsigned mid = (lo + hi) / 2;
        if (numerator >= AngleThresholds[mid] * large) lo = mid + 1;
        else hi = mid;
    }
    return (Int32)lo;
}

static Uint16 VectorAngle(Int16 x, Int16 y)
{
    if (x == 0) return y > 0 ? 128 : 384;
    const Uint32 ax = CX4_ABS((Int32)x), ay = CX4_ABS((Int32)y);
    Int32 angle;
    if (!ay) angle = 0;
    else if (ax == ay) angle = 64;
    else if (ay < ax) angle = FirstOctantAngle(ay, ax);
    // For nonzero unequal integer coordinates the angle is never exactly on
    // an octant threshold; floor(128-a) = 127-floor(a).
    else angle = 127 - FirstOctantAngle(ax, ay);
    if ((x < 0) != (y < 0)) angle = -angle;
    if (x < 0) angle += 256;
    return (Uint16)(angle & 511);
}

// raiz quadrada inteira (piso). floor(sqrt(r)) e' matematicamente unico,
// portanto bit-identico a qualquer implementacao correta de _isqrt.
Uint32 SNCX4::ISqrt(Uint32 r)
{
    Uint32 n, root, bit;
    if (r == 0)
        return 0;
    n = (Uint32)r;
    root = 0;
    bit = 0x40000000u;
    while (bit > n)
        bit >>= 2;
    while (bit != 0)
    {
        if (n >= root + bit)
        {
            n -= root + bit;
            root = (root >> 1) + bit;
        }
        else
            root >>= 1;
        bit >>= 2;
    }
    return root;
}

void SNCX4::TransfWireFrame()
{
    Int32 x = C4WFXVal, y = C4WFYVal, z = C4WFZVal - 0x95;
    RotatePair(y, z, -C4WFX2Val);
    RotatePair(x, z, C4WFY2Val);
    RotatePair(x, y, -C4WFDist);

    Int32 denom = 0x90 * (z + 0x95);
    if (denom == 0) denom = 1;
    // The perspective numerator can exceed 32 bits for valid inputs.
    C4WFXVal = (Int16)((Int64)x * C4WFScale * 0x95 / denom);
    C4WFYVal = (Int16)((Int64)y * C4WFScale * 0x95 / denom);
}

void SNCX4::TransfWireFrame2()
{
    Int32 x = C4WFXVal, y = C4WFYVal, z = C4WFZVal;
    RotatePair(y, z, -C4WFX2Val);
    RotatePair(x, z, C4WFY2Val);
    RotatePair(x, y, -C4WFDist);
    C4WFXVal = (Int16)(x * C4WFScale / 256);
    C4WFYVal = (Int16)(y * C4WFScale / 256);
}

void SNCX4::CalcWireFrame()
{
    Int32 ax, ay;
    C4WFXVal = (Int16)(C4WFX2Val - C4WFXVal);
    C4WFYVal = (Int16)(C4WFY2Val - C4WFYVal);
    ax = CX4_ABS((Int32)C4WFXVal);
    ay = CX4_ABS((Int32)C4WFYVal);
    if (ax > ay)
    {
        C4WFDist = (Int16)(ax + 1);
        C4WFYVal = (Int16)(((Int32)C4WFYVal * 256) / ax);
        C4WFXVal = (C4WFXVal < 0) ? (Int16)-256 : (Int16)256;
    }
    else
    {
        if (C4WFYVal != 0)
        {
            C4WFDist = (Int16)(ay + 1);
            C4WFXVal = (Int16)(((Int32)C4WFXVal * 256) / ay);
            C4WFYVal = (C4WFYVal < 0) ? (Int16)-256 : (Int16)256;
        }
        else
            C4WFDist = 0;
    }
}

// Operacoes

void SNCX4::ConvOAM()
{
    Int32 oam, oam2, i;
    Uint16 globalX, globalY;

    if (m_Ram[0x626] >= 128) return;
    oam = (m_Ram[0x626] << 2);
    for (i = 0x1fd; i > oam; i -= 4)
        m_Ram[i] = 0xe0;   // limpa a OAM-a-ser-montada

    globalX = RdW(0x0621);
    globalY = RdW(0x0623);
    oam2 = 0x200 + (m_Ram[0x626] >> 2);

    if (m_Ram[0x0620] != 0)
    {
        Uint8 offset = (Uint8)((m_Ram[0x626] & 3) * 2);
        Uint8 SprCount = (Uint8)(128 - m_Ram[0x626]);
        Int32 prio, k;
        for (prio = 0x30; prio >= 0; prio -= 0x10)
        {
            Int32 src = 0x220;
            for (k = m_Ram[0x0620]; k > 0 && SprCount > 0; k--, src += 16)
            {
                Int16 SprX, SprY;
                Uint8 SprName, SprAttr;
                Uint32 spr;
                if ((m_Ram[src + 4] & 0x30) != prio)
                    continue;
                SprX = (Int16)(RdW(src) - globalX);
                SprY = (Int16)(RdW(src + 2) - globalY);
                SprName = m_Ram[src + 5];
                SprAttr = (Uint8)(m_Ram[src + 4] | m_Ram[src + 6]);
                spr = Rd3(src + 7);
                Int32 SprCnt = RdMem(spr);
                if (SprCnt != 0)
                {
                    spr++;
                    for (; SprCnt > 0 && SprCount > 0; SprCnt--, spr += 4)
                    {
                        Uint8 b0 = RdMem(spr);
                        Uint8 b1 = RdMem(spr + 1);
                        Uint8 b2 = RdMem(spr + 2);
                        Uint8 b3 = RdMem(spr + 3);
                        Int16 X, Y;
                        X = (Int8)b1;
                        if (SprAttr & 0x40)
                            X = (Int16)(-X - ((b0 & 0x20) ? 16 : 8));
                        X = (Int16)(X + SprX);
                        if (X >= -16 && X <= 272)
                        {
                            Y = (Int8)b2;
                            if (SprAttr & 0x80)
                                Y = (Int16)(-Y - ((b0 & 0x20) ? 16 : 8));
                            Y = (Int16)(Y + SprY);
                            if (Y >= -16 && Y <= 224)
                            {
                                m_Ram[oam + 0] = (Uint8)(X & 0xff);
                                m_Ram[oam + 1] = (Uint8)Y;
                                m_Ram[oam + 2] = (Uint8)(SprName + b3);
                                m_Ram[oam + 3] = (Uint8)(SprAttr ^ (b0 & 0xc0));
                                m_Ram[oam2] &= (Uint8)~(3 << offset);
                                if (X & 0x100)
                                    m_Ram[oam2] |= (Uint8)(1 << offset);
                                if (b0 & 0x20)
                                    m_Ram[oam2] |= (Uint8)(2 << offset);
                                oam += 4;
                                SprCount--;
                                offset = (Uint8)((offset + 2) & 6);
                                if (offset == 0)
                                    oam2++;
                            }
                        }
                    }
                }
                else if (SprCount > 0)
                {
                    m_Ram[oam + 0] = (Uint8)SprX;
                    m_Ram[oam + 1] = (Uint8)SprY;
                    m_Ram[oam + 2] = SprName;
                    m_Ram[oam + 3] = SprAttr;
                    m_Ram[oam2] &= (Uint8)~(3 << offset);
                    if (SprX & 0x100)
                        m_Ram[oam2] |= (Uint8)(3 << offset);
                    else
                        m_Ram[oam2] |= (Uint8)(2 << offset);
                    oam += 4;
                    SprCount--;
                    offset = (Uint8)((offset + 2) & 6);
                    if (offset == 0)
                        oam2++;
                }
            }
        }
    }
}

void SNCX4::DoScaleRotate(Int32 row_padding)
{
    Int16 A, B, C, D;
    Int32 XScale, YScale, rot;
    Uint8 w, h;
    Int32 Cx, Cy, outidx, x, y, clear;
    Uint32 LineX, LineY;
    Uint8 bit = 0x80;

    XScale = RdW(0x1f8f);
    if (XScale & 0x8000)
        XScale = 0x7fff;
    YScale = RdW(0x1f92);
    if (YScale & 0x8000)
        YScale = 0x7fff;

    rot = RdW(0x1f80);
    if (rot == 0)
    {
        A = (Int16)XScale; B = 0; C = 0; D = (Int16)YScale;
    }
    else if (rot == 128)
    {
        A = 0; B = (Int16)(-YScale); C = (Int16)XScale; D = 0;
    }
    else if (rot == 256)
    {
        A = (Int16)(-XScale); B = 0; C = 0; D = (Int16)(-YScale);
    }
    else if (rot == 384)
    {
        A = 0; B = (Int16)YScale; C = (Int16)(-XScale); D = 0;
    }
    else
    {
        Int32 idx = rot & 0x1ff;
        A = (Int16)(  (cx4_cos(idx) * XScale) >> 15);
        B = (Int16)(-((cx4_sin(idx) * YScale) >> 15));
        C = (Int16)(  (cx4_sin(idx) * XScale) >> 15);
        D = (Int16)(  (cx4_cos(idx) * YScale) >> 15);
    }

    w = (Uint8)(m_Ram[0x1f89] & ~7);
    h = (Uint8)(m_Ram[0x1f8c] & ~7);

    if (!w || !h) return;
    clear = (w + row_padding / 4) * h / 2;
    if (clear > (Int32)sizeof(m_Ram))
        clear = (Int32)sizeof(m_Ram);
    memset(m_Ram, 0, clear);

    Cx = (Int16)RdW(0x1f83);
    Cy = (Int16)RdW(0x1f86);

    LineX = (Uint32)(Cx * 4096) - (Uint32)(Cx * A) - (Uint32)(Cx * B);
    LineY = (Uint32)(Cy * 4096) - (Uint32)(Cy * C) - (Uint32)(Cy * D);

    outidx = 0;
    for (y = 0; y < h; y++)
    {
        Uint32 X = (Uint32)LineX;
        Uint32 Y = (Uint32)LineY;
        for (x = 0; x < w; x++)
        {
            Uint8 byte;
            if ((X >> 12) >= (Uint32)w || (Y >> 12) >= (Uint32)h)
                byte = 0;
            else
            {
                Uint32 addr = (Y >> 12) * w + (X >> 12);
                byte = m_Ram[0x600 + (addr >> 1)];
                if (addr & 1)
                    byte >>= 4;
            }
            if (byte & 1) m_Ram[outidx]      |= bit;
            if (byte & 2) m_Ram[outidx + 1]  |= bit;
            if (byte & 4) m_Ram[outidx + 16] |= bit;
            if (byte & 8) m_Ram[outidx + 17] |= bit;
            bit >>= 1;
            if (bit == 0)
            {
                bit = 0x80;
                outidx += 32;
            }
            X += A;
            Y += C;
        }
        outidx += 2 + row_padding;
        if (outidx & 0x10)
            outidx &= ~0x10;
        else
            outidx -= w * 4 + row_padding;
        LineX += B;
        LineY += D;
    }
}

void SNCX4::DrawLine(Int32 X1, Int32 Y1, Int16 Z1, Int32 X2, Int32 Y2, Int16 Z2, Uint8 Color)
{
    Int32 i;

    C4WFXVal  = (Int16)X1;
    C4WFYVal  = (Int16)Y1;
    C4WFZVal  = Z1;
    C4WFScale = (Int16)m_Ram[0x1f90];
    C4WFX2Val = (Int16)m_Ram[0x1f86];
    C4WFY2Val = (Int16)m_Ram[0x1f87];
    C4WFDist  = (Int16)m_Ram[0x1f88];
    TransfWireFrame2();
    X1 = (C4WFXVal + 48) * 256;
    Y1 = (C4WFYVal + 48) * 256;

    C4WFXVal = (Int16)X2;
    C4WFYVal = (Int16)Y2;
    C4WFZVal = Z2;
    TransfWireFrame2();
    X2 = (C4WFXVal + 48) * 256;
    Y2 = (C4WFYVal + 48) * 256;

    C4WFXVal  = (Int16)(X1 >> 8);
    C4WFYVal  = (Int16)(Y1 >> 8);
    C4WFX2Val = (Int16)(X2 >> 8);
    C4WFY2Val = (Int16)(Y2 >> 8);
    CalcWireFrame();
    X2 = (Int16)C4WFXVal;
    Y2 = (Int16)C4WFYVal;

    for (i = C4WFDist ? C4WFDist : 1; i > 0; i--)
    {
        if (X1 > 0xff && Y1 > 0xff && X1 < 0x6000 && Y1 < 0x6000)
        {
            Int32 addr = (((Y1 >> 8) >> 3) << 8) - (((Y1 >> 8) >> 3) << 6) + (((X1 >> 8) >> 3) << 4) + ((Y1 >> 8) & 7) * 2;
            Uint8 bit = (Uint8)(0x80 >> ((X1 >> 8) & 7));
            addr &= 0xffff;
            m_Ram[addr + 0x300] &= (Uint8)~bit;
            m_Ram[addr + 0x301] &= (Uint8)~bit;
            if (Color & 1)
                m_Ram[addr + 0x300] |= bit;
            if (Color & 2)
                m_Ram[addr + 0x301] |= bit;
        }
        X1 += X2;
        Y1 += Y2;
    }
}

void SNCX4::DrawWireFrame()
{
    Uint32 line = Rd3(0x1f80);
    Uint32 previousEnd = 0;
    bool haveEnd = false;
    Int32 i;
    for (i = m_Ram[0x0295]; i > 0; i--, line += 5)
    {
        Uint32 p1, p2;
        Int16 X1, Y1, Z1, X2, Y2, Z2;
        Uint8 l0 = RdMem(line), l1 = RdMem(line + 1);
        Uint8 l2 = RdMem(line + 2), l3 = RdMem(line + 3), l4 = RdMem(line + 4);
        const Uint32 bank = (Uint32)m_Ram[0x1f82] << 16;
        const Uint32 first = (l0 << 8) | l1;
        const Uint32 last = (l2 << 8) | l3;
        const bool canDraw = first != 0xffff || haveEnd;
        p1 = bank | (first == 0xffff ? previousEnd : first);
        p2 = bank | last;
        // Only earlier entries in THIS list can supply a continuation.
        // This replaces the unbounded backwards ROM walk with O(1) work.
        if (last != 0xffff) { previousEnd = last; haveEnd = true; }
        if (!canDraw) continue;

        X1 = (Int16)((RdMem(p1 + 0) << 8) | RdMem(p1 + 1));
        Y1 = (Int16)((RdMem(p1 + 2) << 8) | RdMem(p1 + 3));
        Z1 = (Int16)((RdMem(p1 + 4) << 8) | RdMem(p1 + 5));
        X2 = (Int16)((RdMem(p2 + 0) << 8) | RdMem(p2 + 1));
        Y2 = (Int16)((RdMem(p2 + 2) << 8) | RdMem(p2 + 3));
        Z2 = (Int16)((RdMem(p2 + 4) << 8) | RdMem(p2 + 5));
        DrawLine(X1, Y1, Z1, X2, Y2, Z2, l4);
    }
}

void SNCX4::TransformLines()
{
    Int32 i, ptr, ptr2;

    C4WFX2Val = (Int16)m_Ram[0x1f83];
    C4WFY2Val = (Int16)m_Ram[0x1f86];
    C4WFDist  = (Int16)m_Ram[0x1f89];
    C4WFScale = (Int16)m_Ram[0x1f8c];

    ptr = 0;
    for (i = RdW(0x1f80); i > 0 && ptr + 10 < CX4_RAMSIZE; i--, ptr += 0x10)
    {
        C4WFXVal = (Int16)RdW(ptr + 1);
        C4WFYVal = (Int16)RdW(ptr + 5);
        C4WFZVal = (Int16)RdW(ptr + 9);
        TransfWireFrame();
        WrW(ptr + 1, (Uint16)(C4WFXVal + 0x80));
        WrW(ptr + 5, (Uint16)(C4WFYVal + 0x50));
    }
    WrW(0x600, 23);
    WrW(0x602, 0x60);
    WrW(0x605, 0x40);
    WrW(0x600 + 8, 23);
    WrW(0x602 + 8, 0x60);
    WrW(0x605 + 8, 0x40);

    ptr  = 0xb02;
    ptr2 = 0;
    for (i = RdW(0xb00); i > 0 && ptr2 + 0x605 + 1 < CX4_RAMSIZE; i--, ptr += 2, ptr2 += 8)
    {
        C4WFXVal  = (Int16)RdW((m_Ram[ptr] << 4) + 1);
        C4WFYVal  = (Int16)RdW((m_Ram[ptr] << 4) + 5);
        C4WFX2Val = (Int16)RdW((m_Ram[ptr + 1] << 4) + 1);
        C4WFY2Val = (Int16)RdW((m_Ram[ptr + 1] << 4) + 5);
        CalcWireFrame();
        WrW(ptr2 + 0x600, (Uint16)(C4WFDist ? C4WFDist : 1));
        WrW(ptr2 + 0x602, (Uint16)C4WFXVal);
        WrW(ptr2 + 0x605, (Uint16)C4WFYVal);
    }
}

void SNCX4::BitPlaneWave()
{
    static const Uint16 bmpdata[] =
    {
        0x0000, 0x0002, 0x0004, 0x0006, 0x0008, 0x000A, 0x000C, 0x000E,
        0x0200, 0x0202, 0x0204, 0x0206, 0x0208, 0x020A, 0x020C, 0x020E,
        0x0400, 0x0402, 0x0404, 0x0406, 0x0408, 0x040A, 0x040C, 0x040E,
        0x0600, 0x0602, 0x0604, 0x0606, 0x0608, 0x060A, 0x060C, 0x060E,
        0x0800, 0x0802, 0x0804, 0x0806, 0x0808, 0x080A, 0x080C, 0x080E
    };

    Int32 dst = 0;
    Uint32 waveptr = m_Ram[0x1f83];
    Uint16 mask1 = 0xc0c0;
    Uint16 mask2 = 0x3f3f;
    Int32 i, j;

    for (j = 0; j < 0x10; j++)
    {
        do
        {
            Int16 height = (Int16)(-((Int8)m_Ram[waveptr + 0xb00]) - 16);
            for (i = 0; i < 40; i++)
            {
                Uint16 tmp = (Uint16)(RdW(dst + bmpdata[i]) & mask2);
                if (height >= 0)
                {
                    if (height < 8)
                        tmp |= (Uint16)(mask1 & RdW(0xa00 + height * 2));
                    else
                        tmp |= (Uint16)(mask1 & 0xff00);
                }
                WrW(dst + bmpdata[i], tmp);
                height++;
            }
            waveptr = (waveptr + 1) & 0x7f;
            mask1 = (Uint16)((mask1 >> 2) | (mask1 << 6));
            mask2 = (Uint16)((mask2 >> 2) | (mask2 << 6));
        } while (mask1 != 0xc0c0);
        dst += 16;

        do
        {
            Int16 height = (Int16)(-((Int8)m_Ram[waveptr + 0xb00]) - 16);
            for (i = 0; i < 40; i++)
            {
                Uint16 tmp = (Uint16)(RdW(dst + bmpdata[i]) & mask2);
                if (height >= 0)
                {
                    if (height < 8)
                        tmp |= (Uint16)(mask1 & RdW(0xa10 + height * 2));
                    else
                        tmp |= (Uint16)(mask1 & 0xff00);
                }
                WrW(dst + bmpdata[i], tmp);
                height++;
            }
            waveptr = (waveptr + 1) & 0x7f;
            mask1 = (Uint16)((mask1 >> 2) | (mask1 << 6));
            mask2 = (Uint16)((mask2 >> 2) | (mask2 << 6));
        } while (mask1 != 0xc0c0);
        dst += 16;
    }
}

void SNCX4::SprDisintegrate()
{
    Uint32 x, y, i, j;
    Uint8 width = m_Ram[0x1f89];
    Uint8 height = m_Ram[0x1f8c];
    Int32 Cx = (Int16)RdW(0x1f80);
    Int32 Cy = (Int16)RdW(0x1f83);
    Int32 scaleX = (Int16)RdW(0x1f86);
    Int32 scaleY = (Int16)RdW(0x1f8f);
    Uint32 StartX = (Uint32)(-Cx * scaleX + (Cx * 256));
    Uint32 StartY = (Uint32)(-Cy * scaleY + (Cy * 256));
    Int32 src = 0x600;
    Int32 clr = width * height / 2;
    if (src + clr > CX4_RAMSIZE) return;

    memset(m_Ram, 0, clr);
    for (y = StartY, i = 0; i < height; i++, y += scaleY)
    {
        for (x = StartX, j = 0; j < width; j++, x += scaleX)
        {
            if (src < CX4_RAMSIZE && (x >> 8) < width && (y >> 8) < height && (y >> 8) * width + (x >> 8) < 0x2000)
            {
                Uint8 pixel = (j & 1) ? (Uint8)(m_Ram[src] >> 4) : m_Ram[src];
                Int32 idx = (y >> 11) * width * 4 + (x >> 11) * 32 + ((y >> 8) & 7) * 2;
                Uint8 mask = (Uint8)(0x80 >> ((x >> 8) & 7));
                if (pixel & 1) m_Ram[idx]      |= mask;
                if (pixel & 2) m_Ram[idx + 1]  |= mask;
                if (pixel & 4) m_Ram[idx + 16] |= mask;
                if (pixel & 8) m_Ram[idx + 17] |= mask;
            }
            if (j & 1)
                src++;
        }
    }
}

void SNCX4::ProcessSprites()
{
    switch (m_Ram[0x1f4d])
    {
    case 0x00: ConvOAM();          break;   // monta OAM
    case 0x03: DoScaleRotate(0);   break;   // escala/rotacao
    case 0x05: TransformLines();   break;   // transforma linhas
    case 0x07: DoScaleRotate(64);  break;   // escala/rotacao (com padding)
    case 0x08: DrawWireFrame();    break;   // desenha wireframe
    case 0x0b: SprDisintegrate();  break;   // desintegracao
    case 0x0c: BitPlaneWave();     break;   // onda
    default:                       break;
    }
}

void SNCX4::DmaTransfer()
{
    Uint32 src = Rd3(0x1f40);
    Int32  dst = RdW(0x1f45) & 0x1fff;
    Int32  len = RdW(0x1f43);
    if (len > CX4_RAMSIZE - dst) len = CX4_RAMSIZE - dst;
    for (Int32 k = 0; k < len; ++k) m_Ram[dst + k] = RdMem(src + k);
}

void SNCX4::Command(Uint8 uByte)
{
    Int32 i;

    // caso especial: progride o contador de modo
    if (m_Ram[0x1f4d] == 0x0e && uByte < 0x40 && (uByte & 3) == 0)
    {
        m_Ram[0x1f80] = (Uint8)(uByte >> 2);
        return;
    }

    switch (uByte)
    {
    case 0x00:   // processa sprites (sub-comando em $1f4d)
        ProcessSprites();
        break;

    case 0x01:   // desenha wireframe
        memset(m_Ram + 0x300, 0, 16 * 12 * 3 * 4);
        DrawWireFrame();
        break;

    case 0x05:   // propulsao (?)
    {
        Uint32 tmp = 0x10000;
        Uint16 d = RdW(0x1f83);
        if (d)
            tmp = ((tmp / d) * RdW(0x1f81)) >> 8;
        WrW(0x1f80, (Uint16)tmp);
        break;
    }

    case 0x0d:   // define comprimento de vetor
    {
        const Int32 x = (Int16)RdW(0x1f80);
        const Int32 y = (Int16)RdW(0x1f83);
        const Int32 len = (Int16)RdW(0x1f86);
        const Uint32 norm2 = (Uint32)(x*x) + (Uint32)(y*y);
        // Divide after retaining the fractional magnitude. Integer division
        // of len / floor(sqrt(norm2)) previously lost the entire fraction.
        const double scale = norm2 ? len / sqrt((double)norm2) : 0.0;
        C41FXVal = (Int16)(x * scale * 0.98);
        C41FYVal = (Int16)(y * scale * 0.99);
        WrW(0x1f89, (Uint16)C41FXVal);
        WrW(0x1f8c, (Uint16)C41FYVal);
        break;
    }

    case 0x10:   // polar -> retangular
    {
        Int32 tmp = ((Int32)(Int16)RdW(0x1f83) * cx4_cos(RdW(0x1f80) & 0x1ff)) >> 15;
        Wr3(0x1f86, (Uint32)tmp);
        tmp = ((Int32)(Int16)RdW(0x1f83) * cx4_sin(RdW(0x1f80) & 0x1ff)) >> 15;
        Wr3(0x1f89, (Uint32)(tmp - (tmp >> 6)));
        break;
    }

    case 0x13:   // polar -> retangular
    {
        Int32 tmp = ((Int32)RdW(0x1f83) * cx4_cos(RdW(0x1f80) & 0x1ff)) >> 7;
        Wr3(0x1f86, (Uint32)tmp);
        tmp = ((Int32)RdW(0x1f83) * cx4_sin(RdW(0x1f80) & 0x1ff)) >> 7;
        Wr3(0x1f89, (Uint32)tmp);
        break;
    }

    case 0x15:   // pitagoras
        C41FXVal = (Int16)RdW(0x1f80);
        C41FYVal = (Int16)RdW(0x1f83);
        C41FDist = (Int16)ISqrt((Uint32)((Int32)C41FXVal * C41FXVal) + (Uint32)((Int32)C41FYVal * C41FYVal));
        WrW(0x1f80, (Uint16)C41FDist);
        break;

    case 0x1f:   // arco-tangente
        WrW(0x1f86, VectorAngle((Int16)RdW(0x1f80), (Int16)RdW(0x1f83)));
        break;

    case 0x22:   // trapezoide
    {
        Int16 angle1 = (Int16)(RdW(0x1f8c) & 0x1ff);
        Int16 angle2 = (Int16)(RdW(0x1f8f) & 0x1ff);
        Int32 tan1 = (cx4_cos(angle1) != 0) ? (((Int32)cx4_sin(angle1) * 65536) / cx4_cos(angle1)) : (Int32)0x80000000;
        Int32 tan2 = (cx4_cos(angle2) != 0) ? (((Int32)cx4_sin(angle2) * 65536) / cx4_cos(angle2)) : (Int32)0x80000000;
        Int16 y = (Int16)(RdW(0x1f83) - RdW(0x1f89));
        Int32 j;
        for (j = 0; j < 225; j++)
        {
            Int16 left, right;
            if (y >= 0)
            {
                left  = (Int16)((((Uint32)tan1 * (Uint32)y) >> 16) - RdW(0x1f80) + RdW(0x1f86));
                right = (Int16)((((Uint32)tan2 * (Uint32)y) >> 16) - RdW(0x1f80) + RdW(0x1f86) + RdW(0x1f93));
                if (left < 0 && right < 0)
                {
                    left = 1;
                    right = 0;
                }
                else if (left < 0)
                    left = 0;
                else if (right < 0)
                    right = 0;
                if (left > 255 && right > 255)
                {
                    left = 255;
                    right = 254;
                }
                else if (left > 255)
                    left = 255;
                else if (right > 255)
                    right = 255;
            }
            else
            {
                left = 1;
                right = 0;
            }
            m_Ram[j + 0x800] = (Uint8)left;
            m_Ram[j + 0x900] = (Uint8)right;
            y++;
        }
        break;
    }

    case 0x25:   // multiplicacao
    {
        // The register retains only the low 24 bits; unsigned wrap is exact.
        Wr3(0x1f80, Rd3(0x1f80) * Rd3(0x1f83));
        break;
    }

    case 0x2d:   // transforma coordenadas
        C4WFXVal  = (Int16)RdW(0x1f81);
        C4WFYVal  = (Int16)RdW(0x1f84);
        C4WFZVal  = (Int16)RdW(0x1f87);
        C4WFX2Val = (Int16)m_Ram[0x1f89];
        C4WFY2Val = (Int16)m_Ram[0x1f8a];
        C4WFDist  = (Int16)m_Ram[0x1f8b];
        C4WFScale = (Int16)RdW(0x1f90);
        TransfWireFrame2();
        WrW(0x1f80, (Uint16)C4WFXVal);
        WrW(0x1f83, (Uint16)C4WFYVal);
        break;

    case 0x40:   // soma
    {
        Uint16 sum = 0;
        for (i = 0; i < 0x800; i++)
            sum = (Uint16)(sum + m_Ram[i]);
        WrW(0x1f80, sum);
        break;
    }

    case 0x54:   // quadrado (resultado de 48 bits)
    {
        Int32 v = (Int32)(Rd3(0x1f80) << 8) >> 8;   // sinal-extende 24->32
        Int64 a = (Int64)v;
        a *= a;
        Wr3(0x1f83, (Uint32)a);
        Wr3(0x1f86, (Uint32)(a >> 24));
        break;
    }

    case 0x5c:   // registrador imediato (padrao de teste)
        for (i = 0; i < 12 * 4; i++)
            m_Ram[i] = C4TestPattern[i];
        break;

    case 0x89:   // ROM imediata
        m_Ram[0x1f80] = 0x36;
        m_Ram[0x1f81] = 0x43;
        m_Ram[0x1f82] = 0x05;
        break;

    default:
        break;
    }
}

// Interface de barramento ($6000-$7FFF)

Uint8 SNCX4::Read(Uint32 uAddr)
{
    if (uAddr == 0x7f5e)
        return 0;   // status: sempre pronto
    return m_Ram[(uAddr - 0x6000) & (CX4_VISIBLE - 1)];
}

void SNCX4::Write(Uint32 uAddr, Uint8 uData)
{
    m_Ram[(uAddr - 0x6000) & (CX4_VISIBLE - 1)] = uData;
    if (uAddr == 0x7f4f)
        Command(uData);
    else if (uAddr == 0x7f47)
        DmaTransfer();
}
