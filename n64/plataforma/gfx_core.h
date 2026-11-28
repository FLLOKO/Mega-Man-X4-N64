/* Video do PS1 -> N64, dividido em duas camadas:
 *   camada 1 (gfx_core.c): implementa a interface Draw_* do PSY-Z. Guarda a VRAM do
 *     PS1 crua, decodifica as primitivas e converte texturas/paletas para os formatos
 *     do RDP (CI4/CI8 com TLUT RGBA16, RGBA16), com cache.
 *   camada 2 (gfx_*): desenha. No N64 usa o RDP (n64_gfx.c); no banco de testes do PC
 *     um rasterizador que le exatamente os mesmos formatos do RDP (host_gfx.c). */
#ifndef GFX_CORE_H
#define GFX_CORE_H
#include <stdint.h>

#define GFX_W 320
#define GFX_H 240

enum { GFX_CI4 = 0, GFX_CI8 = 1, GFX_RGBA16 = 2 };

typedef struct {
    int fmt;                 /* GFX_CI4 / GFX_CI8 / GFX_RGBA16 */
    const void* pix;         /* pagina de textura ja no formato do RDP */
    int stride;              /* bytes por linha */
    int w, h;                /* em texels (256 x 256 para CI4/CI8, 256 x 256 RGBA16) */
    const uint16_t* tlut;    /* paleta RGBA5551 (16 ou 256 cores), NULL p/ RGBA16 */
    int tlut_n;
    uint32_t key, tlut_key;  /* mudam quando o conteudo muda (para caches da camada 2) */
    uint32_t uid;            /* unico por (textura, paleta, versao): o lote compara so isto */
} GfxTex;

typedef struct { int x, y, u, v; uint8_t r, g, b; } GfxVtx;

/* blend: -1 = opaco; 0 = (B+F)/2; 1 = B+F; 2 = B-F; 3 = B+F/4 (modos do PS1)
 * modulate: 0 = textura crua; 1 = textura * cor / 128 */
void gfx_frame_begin(void);
void gfx_frame_present(int blank);
void gfx_scissor(int x0, int y0, int x1, int y1);              /* inclusivo */
void gfx_fill(int x, int y, int w, int h, uint16_t rgba16);
void gfx_tri(const GfxVtx* a, const GfxVtx* b, const GfxVtx* c, const GfxTex* tex,
             int gouraud, int blend, int modulate);
void gfx_rect(int x, int y, int w, int h, int u, int v, const GfxTex* tex,
              uint8_t r, uint8_t g, uint8_t b, int blend, int modulate);
/* retangulo com textura esticada/espelhada: (s0,t0) no canto (x0,y0), (s1,t1) em (x1,y1) */
void gfx_rect_scaled(int x0, int y0, int x1, int y1, int s0, int t0, int s1, int t1, const GfxTex* tex,
                     uint8_t r, uint8_t g, uint8_t b, int blend, int modulate);
/* copia um retangulo de pixels RGBA16 (ja convertidos) para a tela */
void gfx_blit16(int x, int y, int w, int h, const uint16_t* pix, int stride_px);

/* a camada 1 vai reescrever um buffer de textura/paleta: no N64 espera o RDP terminar
 * de ler o que ja foi enviado; gfx_tex_written avisa que o conteudo mudou */
/* planos de cenario (estilo VDP2 do Saturn): imagem 512x256 RGBA16 com os blocos 16x16 */
void gfx_plane_update_begin(uint16_t* pix, int w, int h);
void gfx_plane_clear_tile(int x, int y);
void gfx_plane_update_switch(uint16_t* pix, int w, int h);
void gfx_plane_session_begin(uint16_t* pix, int w, int h);
void gfx_plane_session_end(void);
void gfx_plane_blit_tile(int x, int y, const GfxTex* t, int u, int v);
void gfx_plane_update_end(void);
void gfx_plane_draw_ci8(uint8_t* const* ck, const uint16_t* tlut, int pw, int ph, int sx0, int sy0, int sx1, int sy1, int px0, int py0, const uint8_t* occ);
void gfx_plane_draw_occ(const uint16_t* pix, int pw, int ph, int sx0, int sy0, int sx1, int sy1, int px0, int py0, const uint8_t* occ);
void gfx_plane_draw(const uint16_t* pix, int pw, int ph, int sx0, int sy0, int sx1, int sy1, int px0, int py0);
void gfx_tex_before_write(void);
void gfx_tex_written(const void* p, int bytes);

/* relogio da plataforma (microssegundos), para medir o custo do video */
uint32_t gfx_time_us(void);

/* conversao de cor PS1 (BGR555 + bit STP) -> RDP (RGBA5551); 0 = transparente */
static inline uint16_t gfx_ps1_to_rgba16(uint16_t c, int transparent_zero) {
    uint16_t r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
    if (c == 0 && transparent_zero) return 0;
    return (uint16_t)((r << 11) | (g << 6) | (b << 1) | 1);
}
#endif
