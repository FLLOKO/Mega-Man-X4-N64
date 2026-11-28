#define HOTD __attribute__((section(".data.hot")))
/* Camada 1 do video (ver gfx_core.h): Draw_* do PSY-Z -> chamadas gfx_*.
 * Recebe as palavras da GPU no formato little-endian do PS1 (o PSY-Z ja normaliza
 * as primitivas em maquinas big-endian; ver be_prims.h). */
#include <psyz.h>
#include <psyz/gpu.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "gfx_core.h"

#define RECT PS1_RECT
#include "libgpu.h"
#include "../draw.h"
#undef RECT

/* ---- VRAM do PS1 (valores nativos de 16 bits) ---- */
static uint16_t* vram;                      /* 1024 x 512 */
#define VR(x, y) vram[(((y) & 511) << 10) | ((x) & 1023)]
/* versao de cada faixa de 64x16 meias-palavras (16 colunas x 32 faixas): uma pagina de
 * textura so reconverte as faixas que mudaram */
static uint32_t band_ver[32][16];
static uint32_t row_ver[512][16];               /* por linha: para as paletas */
static uint32_t ver_counter = 1;
static HOTD uint32_t col_ver[2][16];                  /* por meia-VRAM (256 linhas) e coluna de 64 px */
static HOTD uint32_t tex_gen = 1;                     /* muda quando pagina/paleta sai do cache */
/* estatisticas (para medir custo por quadro) */
HOTD unsigned long gfx_st_blitpx, gfx_st_us_prim, gfx_st_us_conv, gfx_st_skip_tex, gfx_st_skip_fb, gfx_st_clutfail, gfx_st_pagemem, gfx_st_pagefail, gfx_st_load, gfx_st_loadpx, gfx_st_pageconv, gfx_st_clutconv, gfx_st_prims, gfx_st_move, gfx_st_clear;

void gfx_bgplane_init(void);
static void vram_init(void) {
    if (!vram) { vram = calloc(1024 * 512, 2); gfx_bgplane_init(); }
}
static void mark_dirty(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return;
    ver_counter++;
    if (w > 1024) w = 1024;
    if (h > 512) h = 512;
    for (int yy = y & ~15; yy < y + h; yy += 16)
        for (int xx = x & ~63; xx < x + w; xx += 64)
            band_ver[(yy >> 4) & 31][(xx >> 6) & 15] = ver_counter;
    for (int yy = y; yy < y + h; yy++)
        for (int xx = x & ~63; xx < x + w; xx += 64)
            row_ver[yy & 511][(xx >> 6) & 15] = ver_counter;
    for (int yy = y & ~255; yy < y + h; yy += 256)
        for (int xx = x & ~63; xx < x + w; xx += 64)
            col_ver[(yy >> 8) & 1][(xx >> 6) & 15] = ver_counter;
}

/* buffers que o RDP ainda pode estar lendo: liberados 3 quadros depois */
#define NDEFER 1024
static void* defer_ptr[NDEFER];
static uint32_t defer_stamp[NDEFER];
static int defer_n;
static uint32_t frame_counter;
static void defer_free(void* p) {
    if (!p) return;
    if (defer_n == NDEFER) {
        gfx_tex_before_write();                 /* espera o RDP e libera tudo */
        for (int i = 0; i < defer_n; i++) free(defer_ptr[i]);
        defer_n = 0;
    }
    defer_ptr[defer_n] = p; defer_stamp[defer_n] = frame_counter; defer_n++;
}
static void defer_tick(void) {
    int k = 0;
    frame_counter++;
    for (int i = 0; i < defer_n; i++) {
        if (frame_counter - defer_stamp[i] >= 6) free(defer_ptr[i]);   /* o RDP pode estar ate ~3 quadros atras */
        else { defer_ptr[k] = defer_ptr[i]; defer_stamp[k] = defer_stamp[i]; k++; }
    }
    defer_n = k;
}

/* v108: alocacao das texturas com socorro. Quando a memoria acaba ou esta picotada, as
 * texturas ficavam sem lugar e sumiam da tela (retrato, inimigos, cenario). Agora, se o
 * malloc falhar: espera o RDP, libera ja tudo o que estava na fila de liberar e tenta de
 * novo; se ainda faltar, joga fora as paginas menos usadas (nao usadas neste quadro). */
static void* gfx_evict_one(void);
static void pages_frame_mark(void);
static void* tex_alloc(size_t n) {
    void* p = malloc(n);
    if (p) return p;
    gfx_tex_before_write();
    for (int i = 0; i < defer_n; i++) free(defer_ptr[i]);
    defer_n = 0;
    p = malloc(n);
    while (!p && gfx_evict_one()) p = malloc(n);
    return p;
}

/* ---- estado do desenho ---- */
static int area_x0, area_y0, area_x1 = 1023, area_y1 = 511;
static HOTD int ofs_x, ofs_y;
static HOTD unsigned cur_tpage;
static int disp_on = 1, disp_w = 320, disp_h = 240;
static struct { int x, y; } disp_org[2];
static int disp_org_n;
static HOTD int fb_x = 0, fb_y = 0, fb_valid = 1;   /* origem na VRAM do quadro sendo desenhado */
static HOTD int frame_open;
/* pulo de desenho: neste quadro a lista do jogo e percorrida, mas nada e desenhado (a logica do
 * jogo continua a 60; so a imagem fica a do quadro anterior). Os comandos de estado (pagina de
 * textura etc.) continuam valendo, e as cargas na VRAM tambem. */
int gfx_skip_draw;
static HOTD int scissor_dirty = 1;

static void update_fb(void) {
    /* desenha na tela so quando a area de desenho e um dos quadros mostrados */
    fb_valid = 0;
    if (disp_org_n == 0) { fb_x = area_x0; fb_y = area_y0; fb_valid = 1; }
    for (int i = 0; i < disp_org_n; i++) {
        if (area_x0 >= disp_org[i].x && area_x0 < disp_org[i].x + disp_w &&
            area_y0 >= disp_org[i].y && area_y0 < disp_org[i].y + disp_h) {
            fb_x = disp_org[i].x; fb_y = disp_org[i].y; fb_valid = 1;
        }
    }
    scissor_dirty = 1;
}
static void bgp_flush_all(void);
static void ensure_frame(void) {
    if (!frame_open) { bgp_flush_all(); gfx_frame_begin(); frame_open = 1; scissor_dirty = 1; }
    if (scissor_dirty) {
        gfx_scissor(area_x0 - fb_x, area_y0 - fb_y, area_x1 - fb_x, area_y1 - fb_y);
        scissor_dirty = 0;
    }
}

void Draw_Reset(void) { vram_init(); }
void Draw_DisplayEnable(unsigned int on) { disp_on = on != 0; }
unsigned long gfx_core_blank_frames;   /* quadros seguidos com a tela desligada */
int gfx_core_disp_on(void) { return disp_on; }
unsigned short gfx_core_vram_px(int x, int y) { vram_init(); return VR(x & 1023, y & 511); }
void Draw_DisplayArea(unsigned int x, unsigned int y) {
    int known = 0;
    vram_init();
    for (int i = 0; i < disp_org_n; i++) if (disp_org[i].x == (int)x && disp_org[i].y == (int)y) known = 1;
    if (!known) {
        if (disp_org_n < 2) disp_org_n++;
        else disp_org[0] = disp_org[1];
        disp_org[disp_org_n - 1].x = (int)x; disp_org[disp_org_n - 1].y = (int)y;
        update_fb();
    }
    /* trocar o quadro mostrado = o quadro desenhado esta pronto */
    if (frame_open) {
        /* o PS1 nunca fica 1,5 s com a tela desligada desenhando: se ficar, mostra assim mesmo */
        gfx_core_blank_frames = disp_on ? 0 : gfx_core_blank_frames + 1;
        gfx_frame_present(!disp_on && gfx_core_blank_frames < 90);
        frame_open = 0; defer_tick(); pages_frame_mark();
    }
}
/* v114: antes de tocar um video (n64_movie.c): fecha o quadro aberto e libera os planos do
 * cenario (memoria para o video; eles sao refeitos depois) */
static void gfx_bgplane_reset(void);
void gfx_core_external_begin(void) {
    if (frame_open) { gfx_frame_present(0); frame_open = 0; defer_tick(); pages_frame_mark(); }
    gfx_bgplane_reset();
    /* v120: tambem solta as paginas de textura guardadas (sao refeitas sozinhas depois) */
    gfx_tex_before_write();
    for (int i = 0; i < defer_n; i++) free(defer_ptr[i]);
    defer_n = 0;
    pages_frame_mark();
    while (gfx_evict_one()) {}
}
void Draw_DisplayHorizontalRange(unsigned int start, unsigned int end) { (void)start; (void)end; }
void Draw_DisplayVerticalRange(unsigned int start, unsigned int end) { (void)start; (void)end; }
void Draw_SetDisplayMode(DisplayMode* mode) {
    uint32_t v = *(const uint32_t*)mode;             /* le o valor (campos de bits mudam no BE) */
    static const int w[4] = {256, 320, 512, 640};
    disp_w = ((v >> 6) & 1) ? 368 : w[v & 3];
    disp_h = ((v >> 2) & 1) ? 480 : 240;
    update_fb();
}
void Draw_PutDispEnv(DISPENV* disp) { (void)disp; }
int Draw_ExequeSync(void) { return 0; }
void Draw_SetTexpageMode(ParamDrawTexpageMode* p) { cur_tpage = *(const uint32_t*)p & 0x1FF; }
void Draw_SetTextureWindow(unsigned int a, unsigned int b, unsigned int c, unsigned int d) { (void)a; (void)b; (void)c; (void)d; }
void Draw_SetAreaStart(int x, int y) { area_x0 = x; area_y0 = y; update_fb(); }
void Draw_SetAreaEnd(int x, int y) { area_x1 = x; area_y1 = y; scissor_dirty = 1; }
void Draw_SetOffset(int x, int y) { ofs_x = (int)((short)(x << 5) >> 5); ofs_y = (int)((short)(y << 5) >> 5); }
void Draw_SetMask(int bit0, int bit1) { (void)bit0; (void)bit1; }
void Draw_ResetBuffer(void) {}
void Draw_FlushBuffer(void) {}

/* parte de um retangulo da VRAM que cai no quadro atual -> tela */
static void vram_to_screen(int x, int y, int w, int h) {
    int sx = x - fb_x, sy = y - fb_y, x0 = sx < 0 ? 0 : sx, y0 = sy < 0 ? 0 : sy;
    int x1 = sx + w > disp_w ? disp_w : sx + w, y1 = sy + h > disp_h ? disp_h : sy + h;
    if (!fb_valid || x1 <= x0 || y1 <= y0 || gfx_skip_draw) return;
    if (x1 > GFX_W) x1 = GFX_W;
    if (y1 > GFX_H) y1 = GFX_H;
    if (x1 <= x0 || y1 <= y0) return;
    uint16_t* tmp = malloc((size_t)(x1 - x0) * (y1 - y0) * 2);
    if (!tmp) return;
    for (int j = y0; j < y1; j++) for (int i = x0; i < x1; i++)
        tmp[(j - y0) * (x1 - x0) + (i - x0)] = gfx_ps1_to_rgba16(VR(fb_x + i, fb_y + j), 0);
    ensure_frame();
    gfx_st_blitpx += (unsigned long)(x1 - x0) * (y1 - y0);
    gfx_blit16(x0, y0, x1 - x0, y1 - y0, tmp, x1 - x0);
    free(tmp);
}

static int in_display(int x, int y, int w, int h) {
    for (int i = 0; i < disp_org_n; i++)
        if (x >= disp_org[i].x && y >= disp_org[i].y && x + w <= disp_org[i].x + disp_w && y + h <= disp_org[i].y + disp_h) return 1;
    return 0;
}
void Draw_ClearImage(PS1_RECT* r, u_char R, u_char G, u_char B) {
    uint16_t c = (uint16_t)((R >> 3) | ((G >> 3) << 5) | ((B >> 3) << 10));
    vram_init();
    /* limpar o quadro da tela: a imagem fica so na tela do N64 (a VRAM do PS1 nao guarda
     * o que e desenhado), entao nao precisa escrever 76 mil pixels na VRAM a cada quadro */
    if (!in_display(r->x, r->y, r->w, r->h)) {
        for (int y = r->y; y < r->y + r->h; y++) {
            uint16_t* row = &VR(0, y);
            for (int x = r->x; x < r->x + r->w; x++) row[x & 1023] = c;
        }
        mark_dirty(r->x, r->y, r->w, r->h);
    }
    if (fb_valid && !gfx_skip_draw) {
        int sx = r->x - fb_x, sy = r->y - fb_y;
        if (sx < disp_w && sy < disp_h && sx + r->w > 0 && sy + r->h > 0) {
            ensure_frame();
            gfx_fill(sx, sy, r->w, r->h, gfx_ps1_to_rgba16(c, 0));
        }
    }
}
void Draw_LoadImage(PS1_RECT* r, u_long* p) {
    const uint16_t* s = (const uint16_t*)p;
    gfx_st_load++; gfx_st_loadpx += (unsigned long)r->w * r->h;
    vram_init();
    for (int y = 0; y < r->h; y++) for (int x = 0; x < r->w; x++) VR(r->x + x, r->y + y) = *s++;
    mark_dirty(r->x, r->y, r->w, r->h);
    vram_to_screen(r->x, r->y, r->w, r->h);
}
void Draw_StoreImage(PS1_RECT* r, u_long* p) {
    uint16_t* d = (uint16_t*)p;
    vram_init();
    for (int y = 0; y < r->h; y++) for (int x = 0; x < r->w; x++) *d++ = VR(r->x + x, r->y + y);
}
void Draw_MoveImage(PS1_RECT* r, unsigned int dx, unsigned int dy) {
    uint16_t* tmp = malloc((size_t)r->w * r->h * 2);
    vram_init();
    if (!tmp) return;
    for (int y = 0; y < r->h; y++) for (int x = 0; x < r->w; x++) tmp[y * r->w + x] = VR(r->x + x, r->y + y);
    for (int y = 0; y < r->h; y++) for (int x = 0; x < r->w; x++) VR(dx + x, dy + y) = tmp[y * r->w + x];
    free(tmp);
    mark_dirty(dx, dy, r->w, r->h);
    vram_to_screen(dx, dy, r->w, r->h);
}

/* ---- cache de paginas de textura convertidas ---- */
#define NPAGES 32
typedef struct { int used, bpp, tx, ty; uint32_t key, lru; uint32_t bver[16]; uint8_t* pix; } Page;
static Page pages[NPAGES];
static signed char page_idx[3][2][16];          /* (bpp, ty, tx) -> pagina, ou -1 */
static uint32_t lru_clock, key_counter = 1;
static HOTD int caches_init;

static size_t page_bytes(int bpp) { return bpp == 0 ? 256 * 128 : bpp == 1 ? 256 * 256 : 256 * 512; }
static uint32_t page_frame_lru;      /* lru_clock no comeco do quadro */
static void* gfx_evict_one(void) {
    Page* v = NULL;
    for (int k2 = 0; k2 < NPAGES; k2++)
        if (pages[k2].used && pages[k2].lru <= page_frame_lru && (!v || pages[k2].lru < v->lru)) v = &pages[k2];
    if (!v) return NULL;
    tex_gen++; page_idx[v->bpp][v->ty][v->tx] = -1;
    free(v->pix); gfx_st_pagemem -= page_bytes(v->bpp); v->pix = NULL; v->used = 0;
    return (void*)1;
}
static void pages_frame_mark(void) { page_frame_lru = lru_clock; }
static uint32_t band_version(int bpp, int tx, int ty, int b) {
    int cols = bpp == 0 ? 1 : bpp == 1 ? 2 : 4;
    uint32_t v = 0;
    for (int i = 0; i < cols; i++) { uint32_t x = band_ver[ty * 16 + b][(tx + i) & 15]; if (x > v) v = x; }
    return v;
}
static void convert_band(Page* pg, uint8_t* pix, int band) {
    int bx = pg->tx * 64, by = pg->ty * 256;
    uint32_t t0 = gfx_time_us();
    gfx_st_pageconv++;
    for (int y = band * 16; y < band * 16 + 16; y++) {
        if (pg->bpp == 0) {                 /* CI4: 256 texels = 64 palavras por linha */
            uint8_t* d = pix + y * 128;
            for (int x = 0; x < 64; x++) {
                uint16_t v = VR(bx + x, by + y);
                /* PS1: 1o texel nos 4 bits baixos; RDP: 1o texel no nibble alto do 1o byte */
                d[x * 2] = (uint8_t)(((v & 0xF) << 4) | ((v >> 4) & 0xF));
                d[x * 2 + 1] = (uint8_t)((((v >> 8) & 0xF) << 4) | (v >> 12));
            }
        } else if (pg->bpp == 1) {          /* CI8: 256 texels = 128 palavras */
            uint8_t* d = pix + y * 256;
            for (int x = 0; x < 128; x++) { uint16_t v = VR(bx + x, by + y); d[x * 2] = (uint8_t)v; d[x * 2 + 1] = (uint8_t)(v >> 8); }
        } else {                            /* 16 bits */
            uint16_t* d = (uint16_t*)(pix + y * 512);
            for (int x = 0; x < 256; x++) d[x] = gfx_ps1_to_rgba16(VR(bx + x, by + y), 1);
        }
    }
    gfx_st_us_conv += gfx_time_us() - t0;
}
static void caches_setup(void) {
    if (caches_init) return;
    caches_init = 1;
    memset(page_idx, -1, sizeof page_idx);
}
static Page* get_page(int bpp, int tx, int ty) {
    caches_setup();
    int i = page_idx[bpp][ty][tx];
    if (i >= 0) {
        Page* p = &pages[i];
        uint32_t nv[16]; int changed = 0;
        for (int b = 0; b < 16; b++) { nv[b] = band_version(bpp, tx, ty, b); if (nv[b] != p->bver[b]) changed = 1; }
        if (changed) {
            /* buffer novo (o antigo pode estar em uso pelo RDP) */
            uint8_t* np = tex_alloc(page_bytes(bpp));
            if (!np) { gfx_st_pagefail++; gfx_tex_before_write(); np = p->pix; }
            else { memcpy(np, p->pix, page_bytes(bpp)); defer_free(p->pix); }
            for (int b = 0; b < 16; b++) if (nv[b] != p->bver[b]) { convert_band(p, np, b); p->bver[b] = nv[b]; }
            p->pix = np; p->key = key_counter++;
            gfx_tex_written(np, (int)page_bytes(bpp));
        }
        p->lru = ++lru_clock;
        return p;
    }
    Page* p = NULL;
    for (int k = 0; k < NPAGES; k++) {
        if (!pages[k].used) { p = &pages[k]; break; }
        if (!p || pages[k].lru < p->lru) p = &pages[k];
    }
    if (p->used) { tex_gen++; page_idx[p->bpp][p->ty][p->tx] = -1; defer_free(p->pix); gfx_st_pagemem -= page_bytes(p->bpp); p->pix = NULL; p->used = 0; }
    p->pix = tex_alloc(page_bytes(bpp));
    if (!p->pix) { gfx_st_pagefail++; return NULL; }
    gfx_st_pagemem += page_bytes(bpp);
    p->used = 1; p->bpp = bpp; p->tx = tx; p->ty = ty; p->key = key_counter++; p->lru = ++lru_clock;
    for (int b = 0; b < 16; b++) { p->bver[b] = band_version(bpp, tx, ty, b); convert_band(p, p->pix, b); }
    gfx_tex_written(p->pix, (int)page_bytes(bpp));
    page_idx[bpp][ty][tx] = (signed char)(p - pages);
    return p;
}

/* ---- cache de paletas (tabela hash) ---- */
#define NCLUT 1024
#define HBITS 10
typedef struct { int used, n; unsigned clut; uint32_t ver, key, lru; uint16_t* pal; int next; } Clut;
static Clut cluts[NCLUT];
static int chash[1 << HBITS];
static int clut_free_n;
static uint32_t clut_version(unsigned clut, int n) {
    int cx = (clut & 63) * 16, cy = (clut >> 6) & 511;
    uint32_t v = row_ver[cy][cx >> 6];
    if (n == 256) for (int x = cx + 64; x < cx + 256; x += 64) { uint32_t w = row_ver[cy][(x >> 6) & 15]; if (w > v) v = w; }
    return v;
}
static void clut_fill(uint16_t* pal, unsigned clut, int n) {
    int cx = (clut & 63) * 16, cy = (clut >> 6) & 511;
    gfx_st_clutconv++;
    for (int k = 0; k < n; k++) pal[k] = gfx_ps1_to_rgba16(VR(cx + k, cy), 1);
    gfx_tex_written(pal, n * 2);
}
static Clut* get_clut(unsigned clut, int n) {
    static int hinit;
    if (!hinit) { hinit = 1; memset(chash, -1, sizeof chash); }
    unsigned key = clut | (n == 256 ? 0x10000u : 0);
    unsigned h = (key * 2654435761u) >> (32 - HBITS);
    uint32_t ver = clut_version(clut, n);
    for (int i = chash[h]; i >= 0; i = cluts[i].next) {
        Clut* c = &cluts[i];
        if (c->clut == clut && c->n == n) {
            if (c->ver != ver) {
                uint16_t* np = tex_alloc((size_t)n * 2);
                if (!np) { gfx_tex_before_write(); np = c->pal; } else defer_free(c->pal);
                clut_fill(np, clut, n);
                c->pal = np; c->ver = ver; c->key = key_counter++;
            }
            c->lru = ++lru_clock;
            return c;
        }
    }
    /* entrada nova */
    int slot;
    if (clut_free_n < NCLUT) slot = clut_free_n++;
    else {
        /* tabela cheia (raro): esvazia tudo */
        tex_gen++;
        for (int i = 0; i < NCLUT; i++) defer_free(cluts[i].pal);
        memset(cluts, 0, sizeof cluts); memset(chash, -1, sizeof chash);
        clut_free_n = 1; slot = 0;
    }
    Clut* c = &cluts[slot];
    c->pal = tex_alloc((size_t)n * 2);
    if (!c->pal) { gfx_st_clutfail++; if (slot == clut_free_n - 1) clut_free_n--; return NULL; }
    c->used = 1; c->clut = clut; c->n = n; c->ver = ver; c->key = key_counter++; c->lru = ++lru_clock;
    clut_fill(c->pal, clut, n);
    c->next = chash[h]; chash[h] = slot;
    return c;
}

__attribute__((noinline, cold)) static int make_tex_slow(GfxTex* t, unsigned tpage, unsigned clut);
/* cache de 32 combinacoes (tpage, clut). Cada entrada guarda a versao da pagina (colunas
 * de VRAM que ela cobre) e da paleta: escrever em outra parte da VRAM (animacoes) nao
 * invalida as outras entradas. tex_gen cobre pagina/paleta que saiu do cache. */
#define MT_N 32
static HOTD struct { unsigned tpage, clut; uint32_t pv, cv, gen; GfxTex tex; } mt[MT_N];
static inline uint32_t page_ver(int bpp, unsigned tpage) {
    int tx = tpage & 15, ty = (tpage >> 4) & 1, cols = bpp == 0 ? 1 : bpp == 1 ? 2 : 4;
    uint32_t v = 0;
    for (int i = 0; i < cols; i++) { uint32_t x = col_ver[ty][(tx + i) & 15]; if (x > v) v = x; }
    return v;
}
static const GfxTex* make_tex(unsigned tpage, unsigned clut) {
    int bpp = (tpage >> 7) & 3;
    if (bpp == 2 || bpp == 3) { clut = 0; bpp = 2; }
    tpage &= 0x19F;                                  /* (bits de mistura nao importam) */
    unsigned h = ((tpage * 0x9E3779B1u) ^ (clut * 0x85EBCA77u)) >> 27;
    uint32_t pv = page_ver(bpp, tpage), cv = bpp < 2 ? clut_version(clut, bpp == 0 ? 16 : 256) : 0;
    if (mt[h].gen == tex_gen && mt[h].tpage == tpage && mt[h].clut == clut && mt[h].pv == pv && mt[h].cv == cv)
        return &mt[h].tex;
    /* mesma combinacao, mas o jogo escreveu em alguma parte da coluna de VRAM da pagina
     * (animacoes fazem isso todo quadro): se a pagina continua igual (get_page so troca o
     * buffer quando uma faixa que ela usa mudou) e a paleta tambem, a entrada continua valida */
    if (mt[h].tpage == tpage && mt[h].clut == clut && mt[h].gen == tex_gen && mt[h].cv == cv) {
        int tb = bpp, tx = tpage & 15, ty = (tpage >> 4) & 1;
        Page* pg = get_page(tb, tx, ty);
        if (pg && pg->pix == mt[h].tex.pix && pg->key == mt[h].tex.key && mt[h].gen == tex_gen) {
            mt[h].pv = pv;
            return &mt[h].tex;
        }
    }
    if (!make_tex_slow(&mt[h].tex, tpage, clut)) { mt[h].gen = 0; return NULL; }
    mt[h].tpage = tpage; mt[h].clut = clut; mt[h].pv = pv; mt[h].cv = cv; mt[h].gen = tex_gen;
    return &mt[h].tex;
}

static int make_tex_slow(GfxTex* t, unsigned tpage, unsigned clut) {
    int bpp = (tpage >> 7) & 3, tx = tpage & 15, ty = (tpage >> 4) & 1;
    if (bpp == 3) bpp = 2;
    Page* p = get_page(bpp, tx, ty);
    if (!p) return 0;
    t->fmt = bpp == 0 ? GFX_CI4 : bpp == 1 ? GFX_CI8 : GFX_RGBA16;
    t->pix = p->pix; t->w = 256; t->h = 256;
    t->stride = bpp == 0 ? 128 : bpp == 1 ? 256 : 512;
    { static uint32_t uid_next; t->uid = ++uid_next; }
    t->key = p->key; t->tlut = NULL; t->tlut_n = 0; t->tlut_key = 0;
    if (bpp < 2) {
        Clut* c = get_clut(clut, bpp == 0 ? 16 : 256);
        if (!c) return 0;
        t->tlut = c->pal; t->tlut_n = c->n; t->tlut_key = c->key;
    }
    return 1;
}

/* ---- primitivas ---- */
#define TEXTURED 0x04
#define EXTRA_VERTEX 0x08
#define GOURAUD 0x10
#define TRIANGLE 0x20
static int VertexWords(int code, int n) {
    int w;
    if (!n) return 0;
    n--;
    if (!n) return 1;
    w = 1;
    if (code & TEXTURED) { w++; n--; if (!n) return w; }
    if (code & GOURAUD) w++;
    return w;
}
static int prim_words(u_long* packets, int max_len) {
    int len = max_len, code = (int)(*packets >> 24) & 0xFF;
    int isPoly = !(code & 0x40), isLine = (code & 0x40) && !(code & 0x20), isTextured = (code & TEXTURED) != 0;
    int isGouraud = (code & GOURAUD) != 0;
    len--;
    if (isPoly) {
        if (code & TRIANGLE) {
            int nVertices = code & EXTRA_VERTEX ? 4 : 3;
            for (int i = 0; i < nVertices; i++) len -= VertexWords(code, len);
            if (isGouraud) len++;
        }
    } else if (isLine) {
        int padding = 1, nPoints = ((code >> 2) & 3) + 1;
        if (nPoints == 1) { padding = 0; nPoints++; }
        for (int i = 0; len > 0 && i < nPoints; i++) { len--; if (len > 0 && i + 1 < nPoints && isGouraud) len--; }
        if (padding) len--;
    } else {
        len--;
        if (isTextured) len--;
        if ((code & ~3) == 0x60 || (code & ~3) == 0x64) len--;
    }
    return max_len - len;
}

static void draw_line(int x0, int y0, int x1, int y1, uint8_t r, uint8_t g, uint8_t b, int blend) {
    /* linha como quadrilatero de 1 pixel */
    GfxVtx v[4];
    int dx = x1 - x0, dy = y1 - y0, hx = 0, hy = 0;
    if ((dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy)) hy = 1; else hx = 1;
    v[0].x = x0; v[0].y = y0; v[1].x = x1; v[1].y = y1;
    v[2].x = x0 + hx; v[2].y = y0 + hy; v[3].x = x1 + hx; v[3].y = y1 + hy;
    for (int i = 0; i < 4; i++) { v[i].r = r; v[i].g = g; v[i].b = b; v[i].u = v[i].v = 0; }
    gfx_tri(&v[0], &v[1], &v[2], NULL, 0, blend, 0);
    gfx_tri(&v[1], &v[2], &v[3], NULL, 0, blend, 0);
}

/* Poligono (codigos 0x20-0x3F) lido direto da struct big-endian do jogo. Por vertice:
 * [cor r,g,b,pad se gouraud e i>0] short x,y; [u_char u,v; u_short clut/tpage se textura].
 * Mesmo resultado do ramo de poligonos de push_prim. */
__attribute__((noinline)) int Draw_PushPolyBE(const u_long* p, int len) {
    uint32_t tm0 = gfx_time_us();
    unsigned w0 = (unsigned)p[0];
    int code = w0 & 0xFF, semi = (code & 2) != 0, raw = code & 1;
    uint8_t r0 = w0 >> 24, g0 = (w0 >> 16) & 255, b0 = (w0 >> 8) & 255;
    (void)len;
    gfx_st_prims++;
    vram_init();
    if (!fb_valid) { gfx_st_skip_fb++; goto fim; }
    {
        int bx = ofs_x - fb_x, by = ofs_y - fb_y;
        int quad = code & 8, tex = code & 4, gou = code & 0x10, nv = quad ? 4 : 3, k = 1;
        GfxVtx v[4]; unsigned clut = 0, tpage = cur_tpage;
        for (int i = 0; i < nv; i++) {
            if (gou && i > 0) { unsigned c = (unsigned)p[k++]; v[i].r = c >> 24; v[i].g = (c >> 16) & 255; v[i].b = (c >> 8) & 255; }
            else { v[i].r = r0; v[i].g = g0; v[i].b = b0; }
            unsigned xy = (unsigned)p[k++];
            v[i].x = (short)(xy >> 16) + bx; v[i].y = (short)(xy & 0xFFFF) + by;
            v[i].u = v[i].v = 0;
            if (tex) { unsigned uv = (unsigned)p[k++]; v[i].u = uv >> 24; v[i].v = (uv >> 16) & 255;
                if (i == 0) clut = uv & 0xFFFF;
                if (i == 1) tpage = uv & 0x1FF; }
        }
        const GfxTex* tp = NULL;
        if (tex) cur_tpage = tpage;
        if (gfx_skip_draw) goto fim;
        if (tex) { if (!(tp = make_tex(tpage, clut))) { gfx_st_skip_tex++; goto fim; } }
        int blend = semi ? (int)((tpage >> 5) & 3) : -1;
        int mod = tex ? !raw : 1;
        ensure_frame();
        if (quad && tex && !gou && v[0].y == v[1].y && v[2].y == v[3].y && v[0].x == v[2].x && v[1].x == v[3].x &&
            v[0].v == v[1].v && v[2].v == v[3].v && v[0].u == v[2].u && v[1].u == v[3].u &&
            v[1].x > v[0].x && v[2].y > v[0].y) {
            gfx_rect_scaled(v[0].x, v[0].y, v[1].x, v[2].y, v[0].u, v[0].v, v[1].u, v[2].v, tp, r0, g0, b0, blend, mod);
            goto fim;
        }
        gfx_tri(&v[0], &v[1], &v[2], tp, gou, blend, mod);
        if (quad) gfx_tri(&v[1], &v[2], &v[3], tp, gou, blend, mod);
    }
fim:
    gfx_st_us_prim += gfx_time_us() - tm0;
    return 1;
}
/* Retangulo/sprite (codigos 0x60-0x7F) lido direto da struct big-endian do jogo
 * (u_char r,g,b,code; short x,y; u_char u,v; u_short clut; short w,h), sem a conversao
 * para palavras do PS1. Mesmo resultado do caminho de push_prim para retangulos. */
int Draw_PushRectBE(const u_long* p, int len) {
    if (((unsigned)p[0] & 0xE0) != 0x60) return Draw_PushPolyBE(p, len);   /* 0x20-0x3F */
    uint32_t tm0 = gfx_time_us();
    unsigned w0 = (unsigned)p[0];
    int code = w0 & 0xFF, semi = (code & 2) != 0, raw = code & 1, tex = code & 4, k = 1, w, h, u0 = 0, v0 = 0;
    uint8_t r0 = w0 >> 24, g0 = (w0 >> 16) & 255, b0 = (w0 >> 8) & 255;
    (void)len;
    gfx_st_prims++;
    vram_init();
    if (!fb_valid) { gfx_st_skip_fb++; goto fim; }
    if (gfx_skip_draw) goto fim;
    {
        int bx = ofs_x - fb_x, by = ofs_y - fb_y;
        unsigned xy = (unsigned)p[k++], clut = 0;
        int x = (short)(xy >> 16) + bx, y = (short)(xy & 0xFFFF) + by;
        if (tex) { unsigned uv = (unsigned)p[k++]; u0 = uv >> 24; v0 = (uv >> 16) & 255; clut = uv & 0xFFFF; }
        switch ((code >> 3) & 3) {
        case 0: { unsigned wh = (unsigned)p[k++]; w = (wh >> 16) & 0x3FF; h = wh & 0x1FF; break; }
        case 1: w = h = 1; break;
        case 2: w = h = 8; break;
        default: w = h = 16; break;
        }
        const GfxTex* tp = NULL;
        if (tex) { if (!(tp = make_tex(cur_tpage, clut))) { gfx_st_skip_tex++; goto fim; } }
        int blend = semi ? (int)((cur_tpage >> 5) & 3) : -1;
        ensure_frame();
        if (!tex) gfx_rect(x, y, w, h, 0, 0, NULL, r0, g0, b0, blend, 1);
        else gfx_rect(x, y, w, h, u0, v0, tp, r0, g0, b0, blend, !raw);
    }
fim:
    gfx_st_us_prim += gfx_time_us() - tm0;
    return 1;
}
static int push_prim(u_long* p, int max_len);
int Draw_PushPrim(u_long* p, int max_len) {
    uint32_t t0 = gfx_time_us();
    int n = push_prim(p, max_len);
    gfx_st_us_prim += gfx_time_us() - t0;
    return n;
}
static int push_prim(u_long* p, int max_len) {
    int n = prim_words(p, max_len);
    gfx_st_prims++;
    unsigned w0 = (unsigned)p[0];
    int code = (w0 >> 24) & 0xFF, semi = (code & 2) != 0, raw = code & 1;
    uint8_t r0 = w0 & 255, g0 = (w0 >> 8) & 255, b0 = (w0 >> 16) & 255;
    int bx = ofs_x - fb_x, by = ofs_y - fb_y;      /* coordenadas do PS1 -> tela */
    vram_init();
    if (!fb_valid) { gfx_st_skip_fb++; return n; }
    if (gfx_skip_draw && (code & 0xE0) != 0x20 && (code & 0xE0) != 0xE0) return n;
    if ((code & 0xE0) == 0x20) {                   /* poligonos */
        int quad = code & 8, tex = code & 4, gou = code & 0x10, nv = quad ? 4 : 3, k = 1;
        GfxVtx v[4]; unsigned clut = 0, tpage = cur_tpage;
        for (int i = 0; i < nv; i++) {
            if (gou && i > 0) { unsigned c = (unsigned)p[k++]; v[i].r = c & 255; v[i].g = (c >> 8) & 255; v[i].b = (c >> 16) & 255; }
            else { v[i].r = r0; v[i].g = g0; v[i].b = b0; }
            unsigned xy = (unsigned)p[k++];
            v[i].x = (short)(xy & 0xFFFF) + bx; v[i].y = (short)(xy >> 16) + by;
            v[i].u = v[i].v = 0;
            if (tex) { unsigned uv = (unsigned)p[k++]; v[i].u = uv & 255; v[i].v = (uv >> 8) & 255;
                if (i == 0) clut = uv >> 16;
                if (i == 1) tpage = (uv >> 16) & 0x1FF; }
        }
        const GfxTex* tp = NULL;
        if (tex) cur_tpage = tpage;
        if (gfx_skip_draw) return n;
        if (tex) { if (!(tp = make_tex(tpage, clut))) { gfx_st_skip_tex++; return n; } }
        int blend = semi ? (int)((tpage >> 5) & 3) : -1;
        int mod = tex ? !raw : 1;
        ensure_frame();
        /* quadrilatero alinhado aos eixos (sprite espelhado/esticado): retangulo, que no
         * RDP e bem mais barato que dois triangulos */
        if (quad && tex && !gou && v[0].y == v[1].y && v[2].y == v[3].y && v[0].x == v[2].x && v[1].x == v[3].x &&
            v[0].v == v[1].v && v[2].v == v[3].v && v[0].u == v[2].u && v[1].u == v[3].u &&
            v[1].x > v[0].x && v[2].y > v[0].y) {
            gfx_rect_scaled(v[0].x, v[0].y, v[1].x, v[2].y, v[0].u, v[0].v, v[1].u, v[2].v, tp, r0, g0, b0, blend, mod);
            return n;
        }
        gfx_tri(&v[0], &v[1], &v[2], tp, gou, blend, mod);
        if (quad) gfx_tri(&v[1], &v[2], &v[3], tp, gou, blend, mod);
    } else if ((code & 0xE0) == 0x60) {            /* retangulos */
        int tex = code & 4, k = 1, w, h, u0 = 0, v0 = 0;
        unsigned xy = (unsigned)p[k++], clut = 0;
        int x = (short)(xy & 0xFFFF) + bx, y = (short)(xy >> 16) + by;
        if (tex) { unsigned uv = (unsigned)p[k++]; u0 = uv & 255; v0 = (uv >> 8) & 255; clut = uv >> 16; }
        switch ((code >> 3) & 3) {
        case 0: { unsigned wh = (unsigned)p[k++]; w = wh & 0x3FF; h = (wh >> 16) & 0x1FF; break; }
        case 1: w = h = 1; break;
        case 2: w = h = 8; break;
        default: w = h = 16; break;
        }
        const GfxTex* tp = NULL;
        if (tex) { if (!(tp = make_tex(cur_tpage, clut))) { gfx_st_skip_tex++; return n; } }
        int blend = semi ? (int)((cur_tpage >> 5) & 3) : -1;
        ensure_frame();
        if (!tex) gfx_rect(x, y, w, h, 0, 0, NULL, r0, g0, b0, blend, 1);
        else gfx_rect(x, y, w, h, u0, v0, tp, r0, g0, b0, blend, !raw);
    } else if ((code & 0xE0) == 0x40) {            /* linhas */
        int gou = code & 0x10, poly = code & 8, k = 1;
        unsigned xy = (unsigned)p[k++];
        int x0 = (short)(xy & 0xFFFF) + bx, y0 = (short)(xy >> 16) + by;
        int blend = semi ? (int)((cur_tpage >> 5) & 3) : -1;
        ensure_frame();
        while (k < n) {
            unsigned c = w0;
            if (gou) { c = (unsigned)p[k++]; if (k >= n) break; }
            unsigned w = (unsigned)p[k];
            if (w == 0x55555555u || w == 0x50005000u) break;
            k++;
            int x1 = (short)(w & 0xFFFF) + bx, y1 = (short)(w >> 16) + by;
            draw_line(x0, y0, x1, y1, c & 255, (c >> 8) & 255, (c >> 16) & 255, blend);
            x0 = x1; y0 = y1;
            if (!poly) break;
        }
    }
    return n;
}

/* ===================== planos de cenario (como o VDP2 do Saturn) =====================
 * O jogo monta o cenario bloco a bloco (16x16) todo quadro. Aqui cada camada (e cada uma
 * das duas prioridades dela) vira uma imagem permanente de 22x16 blocos (352x256, RGBA16):
 * coluna = coluna absoluta do mapa mod 22, linha = linha do mapa mod 16 (a janela do jogo
 * tem 21x16 blocos). So os blocos que mudam (entram na tela, trocam de desenho, ou cuja
 * textura/paleta mudou de verdade) sao redesenhados; o quadro desenha a camada com poucos
 * retangulos grandes. Sem memoria sobrando, a camada continua como pecas (jeito antigo). */
#define BGP_N 6
#define BGP_W 22
#define BGP_H 16
#define BGP_PW (BGP_W * 16)
#define BGP_PH (BGP_H * 16)
#define BGP_RESERVE_KB 640
#define BGP_RECONFERE 0                           /* v48: reconferir na hora de desenhar (desligado: pesava) */
#define BGP_BUDGET 4096                             /* blocos redesenhados nos planos por quadro */                        /* memoria que fica livre para texturas etc. */
typedef struct { uint32_t key, bver, cver, th; uint16_t tpage, clut; uint8_t u, v, pend, ps; } BgSlot;
/* v109: a imagem do plano e CI8 (1 byte por pixel = paleta da camada x 16 + cor) em pedacos
 * de 64x32 (2 KB cada, alocados so quando tem bloco). Antes era RGBA16 inteira (180 KB por
 * plano). A TLUT de 256 cores e montada das ate 15 paletas que a camada usa; o indice 255 e
 * transparente. Os blocos sao escritos pela CPU direto da VRAM (sem sessao no RDP); cada
 * pedaco alterado ganha um buffer novo no quadro (o RDP pode estar lendo o antigo). */
#define BGP_NSL 15
typedef struct {
    uint8_t* ck[8][6]; uint32_t ckf[8][6]; uint8_t ckd[8][6];
    uint16_t sclut[BGP_NSL], sref[BGP_NSL]; uint32_t sid[BGP_NSL];
    uint16_t* tlut;
    int dead, nfull, npend; uint32_t vgen; uint32_t bmask[16];
    uint8_t occ[8][6];                 /* blocos de 16x16 ocupados em cada pedaco 64x32 da imagem */
    BgSlot s[BGP_H][BGP_W];
    uint16_t pend[BGP_H * BGP_W];
} BgPlane;
static BgPlane* bgp[BGP_N];
static uint16_t bgp_tpage[BGP_N][8];
static int bgp_fast;                               /* camada atual: nada mudou nas texturas/paletas */
unsigned long gfx_st_bgtiles, gfx_st_bgupd;
extern void* memalign(size_t align, size_t size);
extern int gfx_heap_free_kb(void);

static uint32_t bgp_deny[BGP_N];
static BgPlane* bgp_get(int plane) {
    BgPlane* p = bgp[plane];
    if (p) return p->dead ? NULL : p;
    /* sem memoria: so tenta de novo daqui a ~1 s (consultar a memoria livre e caro) */
    if (bgp_deny[plane] && frame_counter - bgp_deny[plane] < 60) return NULL;
    if (gfx_heap_free_kb() < BGP_RESERVE_KB / 2 + (int)(48 * 2048 + sizeof(BgPlane)) / 1024) { bgp_deny[plane] = frame_counter | 1; return NULL; }
    p = calloc(1, sizeof(BgPlane));
    if (!p) return NULL;
    bgp[plane] = p;
    return p;
}
/* versao da regiao de VRAM de um bloco (faixa de 16 linhas x colunas de 64 px) */
static inline uint32_t tile_ver(unsigned tpage, int u, int v) {
    int bpp = (tpage >> 7) & 3, xb = (tpage & 15) * 64, yb = ((tpage >> 4) & 1) * 256;
    int x0 = xb + (bpp == 0 ? u / 4 : bpp == 1 ? u / 2 : u), x1 = x0 + (bpp == 0 ? 4 : bpp == 1 ? 8 : 16) - 1;
    int row = ((yb + v) >> 4) & 31;
    uint32_t a = band_ver[row][(x0 >> 6) & 15], b = band_ver[row][(x1 >> 6) & 15];
    return a > b ? a : b;
}
/* resumo dos pixels de um bloco 16x16 na VRAM: a VRAM e marcada em faixas largas
 * (16 linhas x 64 colunas); quando uma animacao pequena (luzes) escreve na faixa, todos
 * os blocos dela pareciam mudados. Com o resumo, so os que mudaram de verdade sao refeitos */
static uint32_t tile_hash(unsigned tpage, int u, int v) {
    int bpp = (tpage >> 7) & 3, xb = (tpage & 15) * 64, yb = ((tpage >> 4) & 1) * 256;
    int x0 = xb + (bpp == 0 ? u / 4 : bpp == 1 ? u / 2 : u), w = bpp == 0 ? 4 : bpp == 1 ? 8 : 16;
    uint32_t h = 2166136261u;
    for (int y = 0; y < 16; y++) {
        const uint16_t* r = &VR(x0, yb + v + y);
        if (((x0 & 1023) + w) <= 1024) { for (int x = 0; x < w; x++) h = (h ^ r[x]) * 16777619u; }
        else for (int x = 0; x < w; x++) h = (h ^ VR(x0 + x, yb + v + y)) * 16777619u;
    }
    return h;
}
/* faixas de VRAM que os blocos de um plano usam (para saber se vale reconferir) */
static inline void bgp_band_bits(BgPlane* p, unsigned tpage, int u, int v) {
    int bpp = (tpage >> 7) & 3, xb = (tpage & 15) * 64, yb = ((tpage >> 4) & 1) * 256;
    int x0 = xb + (bpp == 0 ? u / 4 : bpp == 1 ? u / 2 : u), x1 = x0 + (bpp == 0 ? 4 : bpp == 1 ? 8 : 16) - 1;
    int row = ((yb + v) >> 4) & 31, b0 = row * 16 + ((x0 >> 6) & 15), b1 = row * 16 + ((x1 >> 6) & 15);
    p->bmask[b0 >> 5] |= 1u << (b0 & 31); p->bmask[b1 >> 5] |= 1u << (b1 & 31);
}
/* versao do CONTEUDO de uma paleta de 16 cores: o jogo reenvia paletas para a VRAM todo
 * quadro (mesmo sem mudar nada); aqui so muda se as cores mudarem de verdade */
#define BGC_N 512
static struct { uint16_t clut, valid; uint32_t ver, id, frame; uint16_t c[16]; } bgc[BGC_N];
static uint32_t bgc_next_id = 1;
static uint32_t bg_clut_id(unsigned clut) {
    unsigned h = ((clut * 0x9E3779B1u) >> 23) & (BGC_N - 1);
    if (bgc[h].valid && bgc[h].clut == clut && bgc[h].frame == frame_counter) return bgc[h].id;   /* ja visto neste quadro */
    uint32_t ver = clut_version(clut, 16);
    bgc[h].frame = frame_counter;
    if (bgc[h].valid && bgc[h].clut == clut && bgc[h].ver == ver) return bgc[h].id;
    int cx = (clut & 63) * 16, cy = (clut >> 6) & 511;
    const uint16_t* src = &VR(cx, cy);
    if (!(bgc[h].valid && bgc[h].clut == clut && memcmp(bgc[h].c, src, 32) == 0)) {
        memcpy(bgc[h].c, src, 32);
        bgc[h].id = bgc_next_id++;
    }
    bgc[h].valid = 1; bgc[h].clut = (uint16_t)clut; bgc[h].ver = ver;
    return bgc[h].id;
}
/* mesma conta, mas sem o atalho "ja visto neste quadro" (usada na hora de desenhar) */
static uint32_t bg_clut_id_now(unsigned clut) {
    unsigned h = ((clut * 0x9E3779B1u) >> 23) & (BGC_N - 1);
    uint32_t ver = clut_version(clut, 16);
    if (bgc[h].valid && bgc[h].clut == clut && bgc[h].ver == ver) return bgc[h].id;
    int cx = (clut & 63) * 16, cy = (clut >> 6) & 511;
    const uint16_t* src = &VR(cx, cy);
    if (!(bgc[h].valid && bgc[h].clut == clut && memcmp(bgc[h].c, src, 32) == 0)) {
        memcpy(bgc[h].c, src, 32);
        bgc[h].id = bgc_next_id++;
    }
    bgc[h].valid = 1; bgc[h].clut = (uint16_t)clut; bgc[h].ver = ver;
    return bgc[h].id;
}
static inline void bgp_mark(BgPlane* p, int rx, int ry) {
    BgSlot* q = &p->s[ry][rx];
    if (!q->pend) { q->pend = 1; p->pend[p->npend++] = (uint16_t)(ry * BGP_W + rx); }
}
static inline void bgp_clear_slot(BgPlane* p, int rx, int ry) {
    BgSlot* q = &p->s[ry][rx];
    if (q->key) { if (p->sref[q->ps]) p->sref[q->ps]--; q->key = 0; p->nfull--; p->occ[ry >> 1][rx >> 2]--; bgp_mark(p, rx, ry); }
}
/* vaga de paleta da camada para uma paleta de 16 cores (-1 = as 15 vagas ocupadas) */
unsigned long gfx_st_ckcow;
static int bgp_pslot(BgPlane* p, unsigned clut) {
    for (int i = 0; i < BGP_NSL; i++) if (p->sref[i] && p->sclut[i] == clut) return i;
    for (int i = 0; i < BGP_NSL; i++) if (!p->sref[i]) { p->sclut[i] = (uint16_t)clut; p->sid[i] = 0xFFFFFFFFu; return i; }
    return -1;
}
/* pedaco 64x32 para escrever neste quadro (buffer novo se o RDP pode estar lendo o antigo) */
static uint8_t* bgp_ckw(BgPlane* p, int cy, int cx) {
    uint8_t* o = p->ck[cy][cx];
    if (o && p->ckf[cy][cx] == frame_counter + 1) return o;
    uint8_t* n = tex_alloc(2048);
    gfx_st_ckcow++;
    if (!n) {
        if (!o) return NULL;
        gfx_tex_before_write(); n = o;              /* sem memoria: espera o RDP e escreve no mesmo */
    } else if (o) { memcpy(n, o, 2048); defer_free(o); }
    else memset(n, 0xFF, 2048);                     /* tudo transparente */
    p->ck[cy][cx] = n; p->ckf[cy][cx] = frame_counter + 1; p->ckd[cy][cx] = 1;
    return n;
}
/* escreve um bloco 16x16 no plano (CI4 da VRAM -> indice vaga*16 + cor). Monta o bloco
 * antes e so mexe no pedaco se mudou de verdade: o auto-reparo e as trocas de cor de paleta
 * (que agora so mudam a TLUT) marcam blocos que continuam iguais, e cada pedaco mexido
 * custa um buffer novo de 2 KB que so e liberado alguns quadros depois */
static void bgp_compose(BgPlane* p, int rx, int ry, const BgSlot* q) {
    uint8_t tb[256];
    if (!q->key) memset(tb, 0xFF, 256);
    else {
        int xb = (q->tpage & 15) * 64 + q->u / 4, yb = ((q->tpage >> 4) & 1) * 256 + q->v;
        uint8_t base = (uint8_t)(q->ps * 16);
        for (int y = 0; y < 16; y++) for (int w = 0; w < 4; w++) {
            uint16_t v = VR(xb + w, yb + y); uint8_t* d = tb + y * 16 + w * 4;
            d[0] = base | (v & 15); d[1] = base | ((v >> 4) & 15); d[2] = base | ((v >> 8) & 15); d[3] = base | (v >> 12);
        }
    }
    int cy = ry >> 1, cx = rx >> 2, off = ((ry & 1) * 16) * 64 + (rx & 3) * 16;
    const uint8_t* o = p->ck[cy][cx];
    if (o) {
        int same = 1;
        for (int y = 0; y < 16 && same; y++) same = memcmp(o + off + y * 64, tb + y * 16, 16) == 0;
        if (same) return;
    } else if (!q->key) return;                     /* pedaco ainda nao existe = transparente */
    uint8_t* c = bgp_ckw(p, cy, cx);
    if (!c) return;
    for (int y = 0; y < 16; y++) memcpy(c + off + y * 64, tb + y * 16, 16);
}
static void bgp_compose_pending(BgPlane* p) {
    for (int i = 0; i < p->npend; i++) {
        int k = p->pend[i]; BgSlot* q = &p->s[k / BGP_W][k % BGP_W];
        q->pend = 0;
        bgp_compose(p, k % BGP_W, k / BGP_W, q);
    }
    gfx_st_bgupd += (unsigned long)p->npend;
    p->npend = 0;
    for (int cy = 0; cy < 8; cy++) for (int cx = 0; cx < 6; cx++)
        if (p->ckd[cy][cx]) { p->ckd[cy][cx] = 0; gfx_tex_written(p->ck[cy][cx], 2048); }
}
/* TLUT da camada: refeita so quando o conteudo de alguma paleta usada muda */
static uint32_t bg_clut_id_now(unsigned clut);
static const uint16_t* bgp_tlut(BgPlane* p) {
    uint32_t ids[BGP_NSL]; int changed = !p->tlut;
    for (int i = 0; i < BGP_NSL; i++) { ids[i] = p->sref[i] ? bg_clut_id_now(p->sclut[i]) : 0; if (ids[i] != p->sid[i]) changed = 1; }
    if (!changed) return p->tlut;
    uint16_t* t = tex_alloc(512);
    if (!t) return p->tlut;
    memset(t, 0, 512);
    for (int i = 0; i < BGP_NSL; i++) if (p->sref[i]) {
        unsigned clut = p->sclut[i]; int cx = (clut & 63) * 16, cy = (clut >> 6) & 511;
        for (int c = 0; c < 16; c++) t[i * 16 + c] = gfx_ps1_to_rgba16(VR(cx + c, cy), 1);
    }
    gfx_tex_written(t, 512);
    if (p->tlut) defer_free(p->tlut);
    p->tlut = t; memcpy(p->sid, ids, sizeof ids);
    return t;
}

/* resumo do que pode mudar a aparencia dos blocos: colunas de VRAM das paginas da camada
 * e o conteudo das linhas de paleta do cenario. Igual ao quadro anterior = caminho rapido */
static uint32_t bgp_colsum[3];
/* atalho de linha: linha igual ao quadro anterior (mesmos blocos, mesma rolagem) com as
 * texturas e paletas da camada intactas nao muda nada nos planos */
#define BGLC_N 24
typedef struct { int nclut; unsigned clut[BGLC_N]; uint32_t cval[BGLC_N]; uint16_t tp[16]; } BgLayerC;
static BgLayerC bglc[3];
typedef struct { const uint32_t* attrs; int16_t ry, absx, tx; uint8_t valid, n; uint16_t t[21]; uint8_t out[21]; uint32_t a[21]; } BgRowC;
static BgRowC bgrc[3][BGP_H];
static int bgp_rowok;
unsigned long gfx_st_bgrowskip;
static void bgp_invalidate_layer(int layer) {
    layer %= 3; bgp_colsum[layer] ^= 0x5A5A5A5Au;
    for (int i = 0; i < BGP_H; i++) bgrc[layer][i].valid = 0;
}
/* diagnostico: L+R+Z + D-esquerda liga/desliga os planos (compara com o desenho original) */
int gfx_bgplanes_off; volatile int gfx_bgplanes_reset_req;
static void gfx_bgplane_reset(void) {
    for (int i = 0; i < BGP_N; i++) {
        if (bgp[i]) { for (int cy = 0; cy < 8; cy++) for (int cx = 0; cx < 6; cx++) defer_free(bgp[i]->ck[cy][cx]); defer_free(bgp[i]->tlut); free(bgp[i]); bgp[i] = NULL; }
        bgp_deny[i] = 0;
    }
    for (int l = 0; l < 3; l++) { for (int r = 0; r < BGP_H; r++) bgrc[l][r].valid = 0; bglc[l].nclut = 0; bgp_colsum[l] ^= 0x5A5A5A5Au; }
}
void gfx_bgplane_layer(int layer, const unsigned* tp_front, const unsigned* tp_back) {
    uint32_t sum = 0;
    if (gfx_bgplanes_reset_req) { gfx_bgplanes_reset_req = 0; gfx_bgplane_reset(); }
    for (int i = 0; i < 8; i++) {
        bgp_tpage[layer][i] = (uint16_t)(tp_front[i] & 0x1FF); bgp_tpage[layer + 3][i] = (uint16_t)(tp_back[i] & 0x1FF);
        unsigned a = tp_front[i] & 0x1FF, b = tp_back[i] & 0x1FF;
        int ba = (a >> 7) & 3, bb = (b >> 7) & 3;
        uint32_t va = page_ver(ba == 3 ? 2 : ba, a), vb = page_ver(bb == 3 ? 2 : bb, b);
        sum = sum * 31u + va; sum = sum * 31u + vb;
    }
    bgp_fast = sum == bgp_colsum[layer % 3];       /* paginas de textura do cenario intactas */
    bgp_colsum[layer % 3] = sum;
    /* linhas inteiras podem ser puladas se, alem disso, nenhuma paleta usada pela camada mudou */
    BgLayerC* L = &bglc[layer % 3];
    int ok = bgp_fast && L->nclut >= 0 && memcmp(L->tp, bgp_tpage[layer], 16) == 0 && memcmp(L->tp + 8, bgp_tpage[layer + 3], 16) == 0;
    if (L->nclut >= 0)
        for (int i = 0; i < L->nclut; i++) {
            unsigned c = L->clut[i];
            uint32_t v = (c & 0x10000) ? clut_version(c & 0xFFFF, 256) : bg_clut_id(c);
            if (v != L->cval[i]) { L->cval[i] = v; ok = 0; }
        }
    memcpy(L->tp, bgp_tpage[layer], 16); memcpy(L->tp + 8, bgp_tpage[layer + 3], 16);
    if (!ok) L->nclut = 0;                         /* refaz a lista nesta passada completa */
    bgp_rowok = ok;
    if (bgp[layer % 3]) bgp[layer % 3]->vgen = ver_counter;
    if (bgp[layer % 3 + 3]) bgp[layer % 3 + 3]->vgen = ver_counter;
}
static void bglc_add(int layer, unsigned c, uint32_t v) {
    BgLayerC* L = &bglc[layer];
    if (L->nclut < 0) return;
    for (int i = 0; i < L->nclut; i++) if (L->clut[i] == c) return;
    if (L->nclut >= BGLC_N) { L->nclut = -1; return; }   /* paletas demais: sem atalho de linha */
    L->clut[L->nclut] = c; L->cval[L->nclut++] = v;
}
/* uma linha de 21 blocos da camada. map = linha do mapa (32 colunas), tx = coluna inicial
 * no mapa, absx = coluna absoluta da primeira, attrs = atributos dos blocos. Devolve quantos
 * blocos precisam virar pecas (semitransparentes ou sem plano) e as colunas deles em out. */
int gfx_bgplane_row(int layer, int ry, const uint16_t* map, int tx, int absx, const uint32_t* attrs, uint8_t* out) {
    int front = layer, back = layer + 3, n = 0, nocache = 0;
    BgRowC* rc = &bgrc[layer][ry & (BGP_H - 1)];
    uint16_t t[21];
    int same = rc->valid && rc->ry == ry && rc->absx == absx && rc->tx == tx && rc->attrs == attrs;
    /* alem dos numeros dos blocos, confere os atributos deles (o jogo pode trocar a tabela
     * de atributos no mesmo endereco, ex.: sala do chefe aranha) */
    uint32_t av[21];
    for (int c = 0; c < 21; c++) { t[c] = map[(tx + c) & 31]; av[c] = attrs[t[c] & 0x3FFF]; same &= t[c] == rc->t[c] && av[c] == rc->a[c]; }
    /* auto-reparo: a cada 4 quadros uma linha de cada camada e refeita do zero (blocos
     * redesenhados a partir do mapa), em rodizio: se algum bloco do plano ficou errado por
     * um caso nao previsto (ex.: sala do chefe aranha), ele se conserta em ~1 s */
    int scrub = (frame_counter & 3) == 0 && ((frame_counter >> 2) & (BGP_H - 1)) == (unsigned)(ry & (BGP_H - 1));
    if (scrub) same = 0;
    if (same && bgp_rowok) {
        gfx_st_bgrowskip++;
        n = rc->n;
        for (int i = 0; i < n; i++) out[i] = rc->out[i];
        return n;
    }
    int rx = absx % BGP_W; if (rx < 0) rx += BGP_W;
    int ry0 = ry;
    unsigned last_clut = 0xFFFFFFFFu; uint32_t last_cv = 0;
    ry &= BGP_H - 1;
    for (int c = 0; c < 21; c++, rx = rx + 1 == BGP_W ? 0 : rx + 1) {
        unsigned tile = t[c];
        BgPlane* pf = bgp[front]; BgPlane* pb = bgp[back];
        if (tile == 0 || (tile & 0x4000)) {         /* vazio ou semitransparente: fora dos planos */
            if (pf && pf->s[ry][rx].key) bgp_clear_slot(pf, rx, ry);
            if (pb && pb->s[ry][rx].key) bgp_clear_slot(pb, rx, ry);
            if (tile) out[n++] = (uint8_t)c;
            continue;
        }
        int plane = (tile & 0x8000) ? back : front;
        BgPlane* p = bgp_get(plane);
        if (!p) { out[n++] = (uint8_t)c; nocache = 1; continue; }
        BgPlane* other = plane == front ? pb : pf;
        if (other && other->s[ry][rx].key) bgp_clear_slot(other, rx, ry);
        uint32_t attr = av[c];
        unsigned clut = 0x7900 | ((attr & 0xF000) >> 6) | ((attr & 0xF00) >> 8);
        unsigned tpage = bgp_tpage[plane][(attr >> 24) & 7];
        int u = (attr >> 12) & 0xF0, v = (attr >> 16) & 0xF0;
        uint32_t key = (tile & 0x3FFF) | ((uint32_t)tpage << 14) | 0x80000000u;
        BgSlot* q = &p->s[ry][rx];
        gfx_st_bgtiles++;
        int is4 = ((tpage >> 7) & 3) == 0;
        if (!is4) {                                 /* bloco de 8/16 bits: fica fora do plano CI8 */
            if (q->key) bgp_clear_slot(p, rx, ry);
            out[n++] = (uint8_t)c;
            continue;
        }
        if (clut != last_clut) { last_clut = clut; last_cv = is4 ? bg_clut_id(clut) : clut_version(clut, 256); bglc_add(layer, is4 ? clut : (clut | 0x10000), last_cv); }
        if (q->key == key && q->clut == clut && q->u == u && q->v == v && !scrub) {
            uint32_t cv = last_cv;
            if (bgp_fast && q->cver == cv) continue;
            uint32_t bv = tile_ver(tpage, u, v);
            if (q->bver == bv && q->cver == cv) continue;
            q->bver = bv;
            q->cver = cv;
            bgp_mark(p, rx, ry);
            continue;
        }
        {   /* vaga de paleta da camada para a paleta deste bloco */
            if (q->key && p->sref[q->ps]) p->sref[q->ps]--;
            int ps = bgp_pslot(p, clut);
            if (ps < 0) {                           /* paletas demais na camada: bloco fora do plano */
                if (q->key) { q->key = 0; p->nfull--; p->occ[ry >> 1][rx >> 2]--; bgp_mark(p, rx, ry); }
                out[n++] = (uint8_t)c;
                continue;
            }
            p->sref[ps]++; q->ps = (uint8_t)ps;
        }
        if (!q->key) { p->nfull++; p->occ[ry >> 1][rx >> 2]++; }
        q->key = key; q->tpage = (uint16_t)tpage; q->clut = (uint16_t)clut; q->u = (uint8_t)u; q->v = (uint8_t)v;
        bgp_band_bits(p, tpage, u, v);
        q->bver = tile_ver(tpage, u, v); q->cver = last_cv;
        bgp_mark(p, rx, ry);
    }
    rc->valid = !nocache; rc->ry = (int16_t)ry0; rc->absx = (int16_t)absx; rc->tx = (int16_t)tx; rc->attrs = attrs; rc->n = (uint8_t)n;
    for (int c = 0; c < 21; c++) { rc->t[c] = t[c]; rc->a[c] = av[c]; }
    for (int i = 0; i < n; i++) rc->out[i] = out[i];
    return n;
}

/* No console, cada sessao de redesenho de plano (attach/detach) faz um sync completo: o
 * RSP para ate o RDP terminar tudo, e a CPU fica presa esperando a fila (o perfil no
 * console mostrou ~17 ms/quadro em rspq_next_buffer / deferred_poll). Aqui os blocos
 * pendentes de TODOS os planos sao redesenhados de uma vez no comeco do quadro, antes de
 * prender a tela: uma sessao so (um sync completo) em vez de uma por plano. As listas de
 * pendentes ja estao completas aqui (sao montadas na logica do jogo, antes da lista de
 * desenho); e o mesmo trabalho que gfx_bgplane_draw fazia ao chegar em cada plano. */
static void bgp_flush_all(void) {
#ifndef N64
    if (getenv("X4_CKSTAT") && frame_counter % 300 == 0) { int n = 0, pl = 0; for (int i = 0; i < BGP_N; i++) if (bgp[i]) { pl++; for (int k = 0; k < 48; k++) if ((&bgp[i]->ck[0][0])[k]) n++; } fprintf(stderr, "CK planos %d pedacos %d = %d KB (antes %d KB) copias %lu\n", pl, n, n * 2, pl * 180, gfx_st_ckcow); gfx_st_ckcow = 0; }
#endif
    for (int plane = 0; plane < BGP_N; plane++) {
        BgPlane* p = bgp[plane];
        if (p && p->npend) bgp_compose_pending(p);
    }
}
/* o plano tem algo para desenhar? */
int gfx_bgplane_has(int plane) { BgPlane* p = bgp[plane]; return p && (p->nfull > 0 || p->npend > 0); }

/* comando do jogo na lista de desenho: aplica as mudancas e desenha o plano */
void gfx_bgplane_draw(int plane, int xpos, int ypos) {
    if (gfx_skip_draw) return;
    { extern int n64_test_mode; if (n64_test_mode == 2) return; }
    BgPlane* p = bgp[plane];
    if (!p) return;
    vram_init();
    if (!fb_valid) return;
    ensure_frame();
#if BGP_RECONFERE
    if (p->vgen != ver_counter && p->nfull) {
        /* so reconfere se mudou uma faixa de VRAM que este plano usa, ou uma paleta dele
         * (as paletas sao reenviadas todo quadro, mas quase sempre iguais) */
        int need = 0;
        for (int w = 0; w < 16 && !need; w++) {
            uint32_t m = p->bmask[w];
            while (m) { int b = __builtin_ctz(m); m &= m - 1; int bi = w * 32 + b; if (band_ver[bi >> 4][bi & 15] > p->vgen) { need = 1; break; } }
        }
        if (!need) {
            BgLayerC* L = &bglc[plane % 3];
            if (L->nclut < 0) need = 1;
            else for (int i = 0; i < L->nclut && !need; i++) {
                unsigned c = L->clut[i];
                if (c & 0x10000) { if (clut_version(c & 0xFFFF, 256) != L->cval[i]) need = 1; }
                else if (bg_clut_id_now(c) != L->cval[i]) need = 1;
            }
        }
        if (!need) p->vgen = ver_counter;
    }
    if (p->vgen != ver_counter && p->nfull) {
        /* a VRAM (desenhos ou paletas) mudou depois da passada do jogo (o jogo envia as
         * animacoes do cenario para a VRAM depois de montar o quadro): confere de novo os
         * blocos do plano, senao blocos animados ficam um quadro atrasados em relacao aos
         * que acabaram de entrar na tela (tremida em linhas de luzes ao andar) */
        unsigned lc = 0xFFFFFFFFu; uint32_t lv = 0;
        for (int k = 0; k < BGP_H * BGP_W; k++) {
            BgSlot* q = &p->s[k / BGP_W][k % BGP_W];
            if (!q->key) continue;
            uint32_t bv = tile_ver(q->tpage, q->u, q->v), cv;
            if (((q->tpage >> 7) & 3) == 0) { if (q->clut != lc) { lc = q->clut; lv = bg_clut_id_now(q->clut); } cv = lv; }
            else cv = clut_version(q->clut, 256);
            if (bv == q->bver && cv == q->cver) continue;
            if (cv == q->cver) { uint32_t th = tile_hash(q->tpage, q->u, q->v); q->bver = bv; if (th == q->th) continue; q->th = th; }
            else { q->bver = bv; q->cver = cv; q->th = tile_hash(q->tpage, q->u, q->v); }
            bgp_mark(p, k % BGP_W, k / BGP_W);
        }
        p->vgen = ver_counter;
    }
#endif
    /* limite de blocos redesenhados por quadro: quando uma camada muda inteira (troca de
     * area, de pagina de textura) eram ~300 blocos num quadro so e esse quadro atrasava
     * (tranco na rolagem). Os que passam do limite sao limpos no plano e desenhados direto
     * na tela neste quadro, e entram no plano nos quadros seguintes */
    int nlate = 0; static uint16_t late[1];
    if (p->npend) bgp_compose_pending(p);
    if (!p->nfull) return;
    /* janela de blocos do jogo: 21 colunas x 16 linhas a partir de -(pos & 15) */
    int bx = ofs_x - fb_x, by = ofs_y - fb_y;
    int sx0 = bx - (xpos & 15), sy0 = by - (ypos & 15), sx1 = sx0 + 21 * 16, sy1 = sy0 + 16 * 16;
    int ax = xpos >> 4; int cx = ax % BGP_W; if (cx < 0) cx += BGP_W;
    int px0 = cx * 16, py0 = ((ypos >> 4) & (BGP_H - 1)) * 16;
    int cx0 = area_x0 - fb_x, cy0 = area_y0 - fb_y, cx1 = area_x1 - fb_x + 1, cy1 = area_y1 - fb_y + 1;
    if (cx0 < 0) cx0 = 0;
    if (cy0 < 0) cy0 = 0;
    if (cx1 > 320) cx1 = 320;
    if (cy1 > 240) cy1 = 240;
    if (sx0 < cx0) { px0 = (px0 + cx0 - sx0) % BGP_PW; sx0 = cx0; }
    if (sy0 < cy0) { py0 = (py0 + cy0 - sy0) % BGP_PH; sy0 = cy0; }
    if (sx1 > cx1) sx1 = cx1;
    if (sy1 > cy1) sy1 = cy1;
    if (sx1 <= sx0 || sy1 <= sy0) return;
    {   const uint16_t* tl = bgp_tlut(p);
        if (tl) gfx_plane_draw_ci8(&p->ck[0][0], tl, BGP_PW, BGP_PH, sx0, sy0, sx1, sy1, px0, py0, &p->occ[0][0]); }
    if (nlate) {   /* blocos que ainda nao entraram no plano: direto na tela, por cima dele */
        int wx0 = bx - (xpos & 15), wy0 = by - (ypos & 15), ry0 = (ypos >> 4) & (BGP_H - 1);
        for (int i = 0; i < nlate; i++) {
            int k = late[i]; BgSlot* q = &p->s[k / BGP_W][k % BGP_W];
            int c = (k % BGP_W - cx + BGP_W) % BGP_W, r = (k / BGP_W - ry0 + BGP_H) % BGP_H;
            if (c >= 21) continue;
            const GfxTex* t = make_tex(q->tpage, q->clut);
            if (t) gfx_rect(wx0 + c * 16, wy0 + r * 16, 16, 16, q->u, q->v, t, 128, 128, 128, -1, 0);
        }
    }
}

/* ===================== objeto de sprite num comando so =====================
 * O PS1 recebe cada peca 16x16 de um objeto como dois pacotes (troca de pagina + sprite).
 * No N64 cada pacote passa pela lista do jogo, pela conversao de bytes, pela leitura do
 * pacote e pela busca da textura: o dragao verde (~190 pecas) custava ~3-5 ms de CPU por
 * quadro so nisso. Aqui o objeto inteiro chega num comando com a lista das pecas ja pronta
 * e cada peca vai direto para o mesmo desenho de antes (gfx_rect / gfx_rect_scaled), na
 * mesma ordem: a imagem e a mesma. Textura repetida da peca anterior nao e procurada de novo. */
typedef struct { short x, y; unsigned short tpage, clut; unsigned char u, v, poly, w, h, u0, u1, v0, v1, pad[3]; } N64Piece;
unsigned long gfx_st_objcmd, gfx_st_objpieces;
static int obj_cmd(const u_long* buf, int len, void* ud) {
    (void)ud; (void)len;
    unsigned w0 = (unsigned)buf[0], w1 = (unsigned)buf[1];
    const N64Piece* pc = (const N64Piece*)(uintptr_t)buf[2];
    int n = (int)((w0 >> 8) & 0x3FF), semi = (w0 >> 22) & 1;
    short ox = (short)(w1 & 0xFFFF), oy = (short)(w1 >> 16);
    gfx_st_objcmd++; gfx_st_objpieces += (unsigned long)n;
    if (gfx_skip_draw) { if (n > 0) cur_tpage = pc[n - 1].tpage; return 4; }
    vram_init();
    if (!fb_valid) { gfx_st_skip_fb += (unsigned long)n; return 4; }
    int bx = ofs_x - fb_x, by = ofs_y - fb_y;
    unsigned last_tp = 0xFFFFFFFFu, last_cl = 0xFFFFFFFFu; const GfxTex* tp = NULL;
    ensure_frame();
    for (int i = 0; i < n; i++, pc++) {
        unsigned tpage = pc->tpage;
        cur_tpage = tpage;
        if (tpage != last_tp || pc->clut != last_cl) {
            last_tp = tpage; last_cl = pc->clut;
            tp = make_tex(tpage, pc->clut);
        }
        gfx_st_prims++;
        if (!tp) { gfx_st_skip_tex++; continue; }
        int blend = semi ? (int)((tpage >> 5) & 3) : -1;
        int x0 = (short)(ox + pc->x) + bx, y0 = (short)(oy + pc->y) + by;
        if (!pc->poly) gfx_rect(x0, y0, 16, 16, pc->u, pc->v, tp, 128, 128, 128, blend, 0);
        else gfx_rect_scaled(x0, y0, (short)(ox + pc->x + pc->w) + bx, (short)(oy + pc->y + pc->h) + by,
                             pc->u1, pc->v0, pc->u0, pc->v1, tp, 128, 128, 128, blend, 0);
    }
    return 4;
}
static int bgp_cmd(const u_long* buf, int len, void* ud) {
    (void)ud; (void)len;
    unsigned w0 = (unsigned)buf[0], w1 = (unsigned)buf[1];
    gfx_bgplane_draw((int)(w0 & 0xFF) % BGP_N, (short)(w1 & 0xFFFF), (short)(w1 >> 16));
    return 2;
}
void gfx_bgplane_init(void) {
    Psyz_GpuRegisterCommandHandler(0xD0, bgp_cmd, NULL);
    Psyz_GpuRegisterCommandHandler(0xD2, obj_cmd, NULL);
}
