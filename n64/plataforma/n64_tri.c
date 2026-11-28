/* Triangulos do RDP montados no processador principal: porte direto de
 * libdragon/src/rdpq/rdpq_tri.c (dominio publico, Unlicense), escrevendo num buffer
 * proprio em vez da fila da libdragon. Gerado por tools/port_tri.py. */
#include <stdint.h>
#include <math.h>
#include <float.h>
#ifndef CLAMP
#define CLAMP(x, lo, hi) ((x) < (lo) ? (lo) : (x) > (hi) ? (hi) : (x))
#endif
#ifndef MAX
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#endif
#define _carg(value, mask, shift) (((uint32_t)((value) & (mask))) << (shift))
typedef struct { uint32_t* p; } tw_t;
static inline void tw_put(tw_t* w, uint32_t v) { *w->p++ = v; }
/** @brief Converts a float to a s16.16 fixed point number */
static int32_t float_to_s16_16(float f)
{
    // Currently the float must be clamped to this range because
    // otherwise the trunc.w.s instruction can potentially trigger
    // an unimplemented operation exception due to integer overflow.
    // TODO: maybe handle the exception? Clamp the value in the exception handler?
    if (f >= 32768.f) {
        return 0x7FFFFFFF;
    }

    if (f < -32768.f) {
        return 0x80000000;
    }

    return floor(f * 65536.f);
}

/** @brief Precomputed information about edges and slopes. */
typedef struct {
    float hx;               ///< High edge (X)
    float hy;               ///< High edge (Y)
    float mx;               ///< Middle edge (X)
    float my;               ///< Middle edge (Y)
    float fy;               ///< Fractional part of Y1 (top vertex)
    float ish;              ///< Inverse slope of higher edge
    float attr_factor;      ///< Inverse triangle normal (used to calculate gradients)
} rdpq_tri_edge_data_t;

__attribute__((always_inline))
static inline void __rdpq_write_edge_coeffs(tw_t *w, rdpq_tri_edge_data_t *data, uint8_t tile, uint8_t mipmaps, const float *v1, const float *v2, const float *v3)
{
    const float x1 = v1[0];
    const float x2 = v2[0];
    const float x3 = v3[0];
    const float y1 = floorf(v1[1]*4)/4;
    const float y2 = floorf(v2[1]*4)/4;
    const float y3 = floorf(v3[1]*4)/4;

    const float to_fixed_11_2 = 4.0f;
    int32_t y1f = CLAMP((int32_t)floorf(v1[1]*to_fixed_11_2), -4096*4, 4095*4);
    int32_t y2f = CLAMP((int32_t)floorf(v2[1]*to_fixed_11_2), -4096*4, 4095*4);
    int32_t y3f = CLAMP((int32_t)floorf(v3[1]*to_fixed_11_2), -4096*4, 4095*4);

    data->hx = x3 - x1;
    data->hy = y3 - y1;
    data->mx = x2 - x1;
    data->my = y2 - y1;
    float lx = x3 - x2;
    float ly = y3 - y2;

    const float nz = (data->hx*data->my) - (data->hy*data->mx);
    data->attr_factor = (fabs(nz) > FLT_MIN) ? (-1.0f / nz) : 0;
    const uint32_t lft = nz < 0;

    data->ish = (fabs(data->hy) > FLT_MIN) ? (data->hx / data->hy) : 0;
    float ism = (fabs(data->my) > FLT_MIN) ? (data->mx / data->my) : 0;
    float isl = (fabs(ly) > FLT_MIN) ? (lx / ly) : 0;
    data->fy = floorf(y1) - y1;

    const float xh = x1 + data->fy * data->ish;
    const float xm = x1 + data->fy * ism;
    const float xl = x2;

    tw_put(w, _carg(lft, 0x1, 23) | _carg(mipmaps ? mipmaps-1 : 0, 0x7, 19) | _carg(tile, 0x7, 16) | _carg(y3f, 0x3FFF, 0));
    tw_put(w, _carg(y2f, 0x3FFF, 16) | _carg(y1f, 0x3FFF, 0));
    tw_put(w, float_to_s16_16(xl));
    tw_put(w, float_to_s16_16(isl));
    tw_put(w, float_to_s16_16(xh));
    tw_put(w, float_to_s16_16(data->ish));
    tw_put(w, float_to_s16_16(xm));
    tw_put(w, float_to_s16_16(ism));





















}

__attribute__((always_inline))
static inline void __rdpq_write_shade_coeffs(tw_t *w, rdpq_tri_edge_data_t *data, const float *v1, const float *v2, const float *v3)
{
    const float mr = (v2[0] - v1[0]) * 255.f;
    const float mg = (v2[1] - v1[1]) * 255.f;
    const float mb = (v2[2] - v1[2]) * 255.f;
    const float ma = (v2[3] - v1[3]) * 255.f;
    const float hr = (v3[0] - v1[0]) * 255.f;
    const float hg = (v3[1] - v1[1]) * 255.f;
    const float hb = (v3[2] - v1[2]) * 255.f;
    const float ha = (v3[3] - v1[3]) * 255.f;

    const float nxR = data->hy*mr - data->my*hr;
    const float nxG = data->hy*mg - data->my*hg;
    const float nxB = data->hy*mb - data->my*hb;
    const float nxA = data->hy*ma - data->my*ha;
    const float nyR = data->mx*hr - data->hx*mr;
    const float nyG = data->mx*hg - data->hx*mg;
    const float nyB = data->mx*hb - data->hx*mb;
    const float nyA = data->mx*ha - data->hx*ma;

    const float DrDx = nxR * data->attr_factor;
    const float DgDx = nxG * data->attr_factor;
    const float DbDx = nxB * data->attr_factor;
    const float DaDx = nxA * data->attr_factor;
    const float DrDy = nyR * data->attr_factor;
    const float DgDy = nyG * data->attr_factor;
    const float DbDy = nyB * data->attr_factor;
    const float DaDy = nyA * data->attr_factor;

    const float DrDe = DrDy + DrDx * data->ish;
    const float DgDe = DgDy + DgDx * data->ish;
    const float DbDe = DbDy + DbDx * data->ish;
    const float DaDe = DaDy + DaDx * data->ish;

    const int32_t final_r = float_to_s16_16(v1[0] * 255.f + data->fy * DrDe);
    const int32_t final_g = float_to_s16_16(v1[1] * 255.f + data->fy * DgDe);
    const int32_t final_b = float_to_s16_16(v1[2] * 255.f + data->fy * DbDe);
    const int32_t final_a = float_to_s16_16(v1[3] * 255.f + data->fy * DaDe);

    const int32_t DrDx_fixed = float_to_s16_16(DrDx);
    const int32_t DgDx_fixed = float_to_s16_16(DgDx);
    const int32_t DbDx_fixed = float_to_s16_16(DbDx);
    const int32_t DaDx_fixed = float_to_s16_16(DaDx);

    const int32_t DrDe_fixed = float_to_s16_16(DrDe);
    const int32_t DgDe_fixed = float_to_s16_16(DgDe);
    const int32_t DbDe_fixed = float_to_s16_16(DbDe);
    const int32_t DaDe_fixed = float_to_s16_16(DaDe);

    const int32_t DrDy_fixed = float_to_s16_16(DrDy);
    const int32_t DgDy_fixed = float_to_s16_16(DgDy);
    const int32_t DbDy_fixed = float_to_s16_16(DbDy);
    const int32_t DaDy_fixed = float_to_s16_16(DaDy);

    tw_put(w, (final_r&0xffff0000) | (0xffff&(final_g>>16)));
    tw_put(w, (final_b&0xffff0000) | (0xffff&(final_a>>16)));
    tw_put(w, (DrDx_fixed&0xffff0000) | (0xffff&(DgDx_fixed>>16)));
    tw_put(w, (DbDx_fixed&0xffff0000) | (0xffff&(DaDx_fixed>>16)));
    tw_put(w, (final_r<<16) | (final_g&0xffff));
    tw_put(w, (final_b<<16) | (final_a&0xffff));
    tw_put(w, (DrDx_fixed<<16) | (DgDx_fixed&0xffff));
    tw_put(w, (DbDx_fixed<<16) | (DaDx_fixed&0xffff));
    tw_put(w, (DrDe_fixed&0xffff0000) | (0xffff&(DgDe_fixed>>16)));
    tw_put(w, (DbDe_fixed&0xffff0000) | (0xffff&(DaDe_fixed>>16)));
    tw_put(w, (DrDy_fixed&0xffff0000) | (0xffff&(DgDy_fixed>>16)));
    tw_put(w, (DbDy_fixed&0xffff0000) | (0xffff&(DaDy_fixed>>16)));
    tw_put(w, (DrDe_fixed<<16) | (DgDe_fixed&0xffff));
    tw_put(w, (DbDe_fixed<<16) | (DaDe_fixed&0xffff));
    tw_put(w, (DrDy_fixed<<16) | (DgDy_fixed&0xffff));
    tw_put(w, (DbDy_fixed<<16) | (DaDy_fixed&0xffff));








}

__attribute__((always_inline))
static inline void __rdpq_write_tex_coeffs(tw_t *w, rdpq_tri_edge_data_t *data, const float *v1, const float *v2, const float *v3)
{
    float s1 = v1[0] * 32.f, t1 = v1[1] * 32.f, invw1 = v1[2];
    float s2 = v2[0] * 32.f, t2 = v2[1] * 32.f, invw2 = v2[2];
    float s3 = v3[0] * 32.f, t3 = v3[1] * 32.f, invw3 = v3[2];

    const float minw = 1.0f / MAX(MAX(invw1, invw2), invw3);







    invw1 *= minw;
    invw2 *= minw;
    invw3 *= minw;

    s1 *= invw1;
    t1 *= invw1;
    s2 *= invw2;
    t2 *= invw2;
    s3 *= invw3;
    t3 *= invw3;

    invw1 *= 0x7FFF;
    invw2 *= 0x7FFF;
    invw3 *= 0x7FFF;

    const float ms = s2 - s1;
    const float mt = t2 - t1;
    const float mw = invw2 - invw1;
    const float hs = s3 - s1;
    const float ht = t3 - t1;
    const float hw = invw3 - invw1;

    const float nxS = data->hy*ms - data->my*hs;
    const float nxT = data->hy*mt - data->my*ht;
    const float nxW = data->hy*mw - data->my*hw;
    const float nyS = data->mx*hs - data->hx*ms;
    const float nyT = data->mx*ht - data->hx*mt;
    const float nyW = data->mx*hw - data->hx*mw;

    const float DsDx = nxS * data->attr_factor;
    const float DtDx = nxT * data->attr_factor;
    const float DwDx = nxW * data->attr_factor;
    const float DsDy = nyS * data->attr_factor;
    const float DtDy = nyT * data->attr_factor;
    const float DwDy = nyW * data->attr_factor;

    const float DsDe = DsDy + DsDx * data->ish;
    const float DtDe = DtDy + DtDx * data->ish;
    const float DwDe = DwDy + DwDx * data->ish;

    const int32_t final_s = float_to_s16_16(s1 + data->fy * DsDe);
    const int32_t final_t = float_to_s16_16(t1 + data->fy * DtDe);
    const int32_t final_w = float_to_s16_16(invw1 + data->fy * DwDe);

    const int32_t DsDx_fixed = float_to_s16_16(DsDx);
    const int32_t DtDx_fixed = float_to_s16_16(DtDx);
    const int32_t DwDx_fixed = float_to_s16_16(DwDx);

    const int32_t DsDe_fixed = float_to_s16_16(DsDe);
    const int32_t DtDe_fixed = float_to_s16_16(DtDe);
    const int32_t DwDe_fixed = float_to_s16_16(DwDe);

    const int32_t DsDy_fixed = float_to_s16_16(DsDy);
    const int32_t DtDy_fixed = float_to_s16_16(DtDy);
    const int32_t DwDy_fixed = float_to_s16_16(DwDy);

    tw_put(w, (final_s&0xffff0000) | (0xffff&(final_t>>16)));  
    tw_put(w, (final_w&0xffff0000));
    tw_put(w, (DsDx_fixed&0xffff0000) | (0xffff&(DtDx_fixed>>16)));
    tw_put(w, (DwDx_fixed&0xffff0000));    
    tw_put(w, (final_s<<16) | (final_t&0xffff));
    tw_put(w, (final_w<<16));
    tw_put(w, (DsDx_fixed<<16) | (DtDx_fixed&0xffff));
    tw_put(w, (DwDx_fixed<<16));
    tw_put(w, (DsDe_fixed&0xffff0000) | (0xffff&(DtDe_fixed>>16)));
    tw_put(w, (DwDe_fixed&0xffff0000));
    tw_put(w, (DsDy_fixed&0xffff0000) | (0xffff&(DtDy_fixed>>16)));
    tw_put(w, (DwDy_fixed&0xffff0000));
    tw_put(w, (DsDe_fixed<<16) | (DtDe_fixed&0xffff));
    tw_put(w, (DwDe_fixed<<16));
    tw_put(w, (DsDy_fixed<<16) | (DtDy_fixed&0xffff));
    tw_put(w, (DwDy_fixed<<16));












}

__attribute__((always_inline))
static inline __attribute__((unused)) void __rdpq_write_zbuf_coeffs(tw_t *w, rdpq_tri_edge_data_t *data, const float *v1, const float *v2, const float *v3)
{
    const float z1 = v1[0] * 0x7FFF;
    const float z2 = v2[0] * 0x7FFF;
    const float z3 = v3[0] * 0x7FFF;

    const float mz = z2 - z1;
    const float hz = z3 - z1;

    const float nxz = data->hy*mz - data->my*hz;
    const float nyz = data->mx*hz - data->hx*mz;

    const float DzDx = nxz * data->attr_factor;
    const float DzDy = nyz * data->attr_factor;
    const float DzDe = DzDy + DzDx * data->ish;

    const int32_t final_z = float_to_s16_16(z1 + data->fy * DzDe);
    const int32_t DzDx_fixed = float_to_s16_16(DzDx);
    const int32_t DzDe_fixed = float_to_s16_16(DzDe);
    const int32_t DzDy_fixed = float_to_s16_16(DzDy);

    tw_put(w, final_z);
    tw_put(w, DzDx_fixed);
    tw_put(w, DzDe_fixed);
    tw_put(w, DzDy_fixed);







}


/* escreve o comando de triangulo em out (palavras de 32 bits); devolve quantas.
 * shade/tex: offsets como em rdpq_trifmt_t (-1 = ausente); posicao em v[0..1] */
int n64_tri_write(uint32_t* out, int shade_off, int tex_off, int tile, const float* v1, const float* v2, const float* v3)
{
    tw_t w = { out };
    uint32_t cmd = 0x08;
    if (shade_off >= 0) cmd |= 0x4;
    if (tex_off >= 0) cmd |= 0x2;
    const float* t;
    if (v1[1] > v2[1]) { t = v1; v1 = v2; v2 = t; }
    if (v2[1] > v3[1]) { t = v2; v2 = v3; v3 = t; }
    if (v1[1] > v2[1]) { t = v1; v1 = v2; v2 = t; }
    rdpq_tri_edge_data_t data;
    __rdpq_write_edge_coeffs(&w, &data, (uint8_t)tile, 0, v1, v2, v3);
    out[0] |= cmd << 24;
    if (shade_off >= 0) __rdpq_write_shade_coeffs(&w, &data, v1 + shade_off, v2 + shade_off, v3 + shade_off);
    if (tex_off >= 0) __rdpq_write_tex_coeffs(&w, &data, v1 + tex_off, v2 + tex_off, v3 + tex_off);
    return (int)(w.p - out);
}
