#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#define HOTD __attribute__((section(".data.hot")))
/* Camada 2 do video no N64: desenha com o RDP (rdpq da libdragon).
 * Recebe da camada 1 (gfx_core.c) primitivas ja em coordenadas de tela e texturas ja
 * nos formatos do RDP (CI4/CI8 + TLUT RGBA16, ou RGBA16). */
#include <libdragon.h>
#include <string.h>
#include "gfx_core.h"

int n64_gfx_started;
static uint32_t presents;                 /* main.c para de usar o console de texto */
static surface_t* cur_surf;
static int frame_live;

/* estado em cache para nao repetir comandos */
static HOTD int cur_mode = -1;            /* chave do modo atual (ou -2 = modo fill) */
static HOTD uint32_t up_key, up_s0, up_t0, up_s1, up_t1;   /* ultimo upload de textura */
static HOTD uint32_t tlut_key_cur;
static HOTD unsigned long gfx_st_uploads, uploads_shown;
static HOTD const void* up_pix;
static HOTD const void* img_pix; static int img_fmt = -1;   /* ultima imagem de textura configurada no RDP */
static void tlut_invalidate(void);
static HOTD uint32_t prim_cur = 0xFFFFFFFFu;          /* ultima cor "prim" enviada */
static HOTD int sc_x0 = -1, sc_y0, sc_x1, sc_y1;        /* ultima area de recorte enviada */
static void flush_pending(void);

/* ---- comandos crus no buffer da libdragon (sem as funcoes rdpq_* de cada comando) ----
 * A sincronizacao automatica da libdragon fica desligada no desenho do jogo; as tres
 * sincronizacoes do RDP sao emitidas aqui, so quando algo foi desenhado desde a ultima:
 *   pipe: antes de mudar modo/cores/tesoura/imagem de textura
 *   tile: antes de mudar um descritor de tile
 *   load: antes de carregar a TMEM */
#define RQ8(cmd, a0, a1) rspq_write(RDPQ_OVL_ID, (cmd), (a0), (a1))
static HOTD uint8_t dp_pipe, dp_tile, dp_load;
int n64_test_mode;   /* L+R+Z + D-cima: 0 normal, 1 sem sprites, 2 sem cenario, 3 espelho em copia, 4 medidor curto */
static inline void sy_pipe(void) { if (dp_pipe) { RQ8(0x27, 0, 0); dp_pipe = 0; } }
static inline void sy_tile(void) { if (dp_tile) { RQ8(0x28, 0, 0); dp_tile = 0; } }
static inline void sy_load(void) { if (dp_load) { RQ8(0x26, 0, 0); dp_load = 0; } }
static inline void sy_all(void) { sy_pipe(); sy_tile(); sy_load(); }
static inline void drawn(void) { dp_pipe = dp_tile = dp_load = 1; }
#define AUTOSYNC_ALL (RDPQ_CFG_AUTOSYNCPIPE | RDPQ_CFG_AUTOSYNCLOAD | RDPQ_CFG_AUTOSYNCTILE)
/* trechos que usam a libdragon por inteiro (texto, blit, telas de aviso): liga a
 * sincronizacao automatica dela so durante eles */
static void ld_begin(void) { sy_all(); rdpq_config_enable(AUTOSYNC_ALL); }
static void ld_end(void) { rdpq_config_disable(AUTOSYNC_ALL); drawn(); }

static void gfx_init(void) {
    if (n64_gfx_started) return;
    n64_gfx_started = 1;
    console_close();
    display_close();
    display_init(RESOLUTION_320x240, DEPTH_16_BPP, 3, GAMMA_NONE, FILTERS_DISABLED);
    rdpq_init();
    rdpq_text_register_font(1, rdpq_font_load_builtin(FONT_BUILTIN_DEBUG_MONO));
    rdpq_config_disable(AUTOSYNC_ALL);
}

/* contador de quadros por segundo (aparece no canto da tela nesta versao de teste) */
extern unsigned long gfx_st_blitpx, gfx_st_pagefail, gfx_st_prims, gfx_st_us_prim, gfx_st_us_conv, gfx_st_skip_tex, gfx_st_skip_fb, gfx_st_clutfail;
static uint32_t fps_t0, fps_frames, fps_shown, prims_shown, ms_prim, ms_conv, ms_wait, wait_acc, heap_kb;
static HOTD uint32_t rdpq_acc, ms_rdpq, rdpwait_acc, ms_rdpwait, frame_acc, ms_frame;
static unsigned long tlut_shown, modes_shown, rects_shown;
extern HOTD unsigned long gfx_st_rects;
extern HOTD unsigned long gfx_st_tlut, gfx_st_modes;
static HOTD uint32_t us_up, us_tl, ms_up, ms_tl;
unsigned long n64_t_otag, n64_t_jogo;
static unsigned long ms_otag, ms_jogo;
unsigned long n64_now_us(void) { return (unsigned long)gfx_time_us(); }
static HOTD int test_nopix, test_noup;          /* testes ao vivo: L+R+Z+A sem pixels, L+R+Z+B sem cargas */
static uint32_t rdp_clk_acc, rdp_pipe_acc, rdp_tmem_acc, ms_rdpclk, ms_rdppipe, ms_rdptmem;
#define DPC_STATUS_R (*(volatile uint32_t*)0xA410000C)
#define DPC_CLOCK_R  (*(volatile uint32_t*)0xA4100010)
#define DPC_PIPE_R   (*(volatile uint32_t*)0xA4100018)
#define DPC_TMEM_R   (*(volatile uint32_t*)0xA410001C)
#define T0 uint32_t _t0 = gfx_time_us()
#define T1 rdpq_acc += gfx_time_us() - _t0
uint32_t gfx_time_us(void) { return (uint32_t)TICKS_READ() / 47u; }   /* ~46,9 MHz */
void n64_vsync_wait_us(uint32_t us) { wait_acc += us; }

void gfx_tex_before_write(void) {
    /* o RDP pode ainda estar lendo o buffer antigo (so em casos raros: falta de memoria) */
    rspq_wait();
    up_key = 0; tlut_invalidate(); up_pix = NULL; img_pix = NULL; prim_cur = 0xFFFFFFFFu; sc_x0 = -1;
}
void gfx_tex_written(const void* p, int bytes) { data_cache_hit_writeback(p, (unsigned long)bytes); }

void gfx_frame_begin(void) {
    gfx_init();
    cur_surf = display_get();
    { extern surface_t* n64_surfs[3]; for (int i = 0; i < 3; i++) { if (n64_surfs[i] == cur_surf) break; if (!n64_surfs[i]) { n64_surfs[i] = cur_surf; break; } } }
    rdpq_attach(cur_surf, NULL);
    dp_pipe = dp_tile = dp_load = 0;      /* quadro novo: o detach anterior fez sync completo */
    frame_live = 1;
    cur_mode = -1; up_key = 0; tlut_invalidate(); up_pix = NULL; img_pix = NULL; prim_cur = 0xFFFFFFFFu; sc_x0 = -1;
}

void n64_diag_text(char* b, int n);
int n64_show_diag = 0;   /* textos de diagnostico na tela: desligados */
/* textos do medidor guardados prontos (rdpq_paragraph) */
#define OV_MAX 32
static rdpq_paragraph_t* ov_par[OV_MAX]; static int16_t ov_px[OV_MAX], ov_py[OV_MAX]; static int ov_n, ov_build;
static uint32_t ov_tick;
static void ov_clear(void) { for (int i = 0; i < ov_n; i++) rdpq_paragraph_free(ov_par[i]); ov_n = 0; }
static void ov_printf(int x, int y, const char* fmt, ...) {
    if (!ov_build || ov_n >= OV_MAX) return;
    char b[160]; va_list ap; va_start(ap, fmt); int len = vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    if (len <= 0) return;
    if (len >= (int)sizeof b) len = sizeof b - 1;
    rdpq_paragraph_t* p = rdpq_paragraph_build(NULL, 1, b, &len);
    if (!p) return;
    ov_par[ov_n] = p; ov_px[ov_n] = (int16_t)x; ov_py[ov_n] = (int16_t)y; ov_n++;
}
static void ov_render(void) { for (int i = 0; i < ov_n; i++) rdpq_paragraph_render(ov_par[i], ov_px[i], ov_py[i]); }
static uint32_t pk_frame, pk_frame_shown, pk_trav, pk_trav_shown, pk_rep_shown; static unsigned long pk_upd, pk_upd_shown;
extern int gfx_bgplanes_off; extern int n64_vsync_timer;
extern unsigned long n64_drop_uv, n64_drop_tmem, n64_drop_rect, n64_drop_sprite;
static uint32_t seg_show_id[3], seg_show_us[3];
static void seg_window(void);
uint32_t n64_t_som; static uint32_t ms_som;
void gfx_frame_present(int blank) {
    if (!frame_live) return;
    flush_pending();
    ld_begin();                            /* daqui ate o fim do quadro: libdragon normal */
    if (blank) {
        rdpq_set_mode_fill(RGBA32(0, 0, 0, 255));
        rdpq_fill_rectangle(0, 0, GFX_W, GFX_H);
    }
    fps_frames++;
    { extern void n64_prof_frame(void); n64_prof_frame(); }
    uint32_t now = (uint32_t)TICKS_READ();
    if (fps_t0 == 0) fps_t0 = now;
    if (TICKS_DISTANCE(fps_t0, now) >= (int)TICKS_PER_SECOND) {
        fps_shown = fps_frames; ov_tick++; seg_window();
        prims_shown = (uint32_t)gfx_st_prims / (fps_frames ? fps_frames : 1); gfx_st_prims = 0;
        ms_prim = (uint32_t)(gfx_st_us_prim / 1000) / (fps_frames ? fps_frames : 1); gfx_st_us_prim = 0;
        ms_conv = (uint32_t)(gfx_st_us_conv / 1000) / (fps_frames ? fps_frames : 1); gfx_st_us_conv = 0;
        ms_wait = wait_acc / 1000 / (fps_frames ? fps_frames : 1); wait_acc = 0;
        ms_rdpq = rdpq_acc / 1000 / (fps_frames ? fps_frames : 1); rdpq_acc = 0;
        ms_rdpwait = rdpwait_acc / 1000 / (fps_frames ? fps_frames : 1); rdpwait_acc = 0;
        ms_frame = frame_acc / 100 / (fps_frames ? fps_frames : 1); frame_acc = 0;
        {   /* picos guardados por 10 s: da tempo de parar de jogar e tirar o print */
            static uint32_t hf[10], hu[10], ht[10]; static int hi;
            extern uint32_t n64_vi_repeats; static uint32_t hr[10], lastrep; uint32_t rp = n64_vi_repeats - lastrep; lastrep = n64_vi_repeats; hr[hi] = rp;
            hf[hi] = pk_frame; hu[hi] = (uint32_t)pk_upd; ht[hi] = pk_trav; hi = (hi + 1) % 10;
            uint32_t mf = 0, mu = 0, st = 0, sr = 0;
            for (int i = 0; i < 10; i++) { if (hf[i] > mf) mf = hf[i]; if (hu[i] > mu) mu = hu[i]; st += ht[i]; sr += hr[i]; }
            pk_frame_shown = mf / 100; pk_upd_shown = mu; pk_trav_shown = st; pk_rep_shown = sr;
            pk_frame = 0; pk_upd = 0; pk_trav = 0;
        }
        tlut_shown = gfx_st_tlut / (fps_frames ? fps_frames : 1); gfx_st_tlut = 0;
        modes_shown = gfx_st_modes / (fps_frames ? fps_frames : 1); gfx_st_modes = 0;
        rects_shown = gfx_st_rects / (fps_frames ? fps_frames : 1); gfx_st_rects = 0;
        ms_up = us_up / 100 / (fps_frames ? fps_frames : 1); us_up = 0;
        ms_otag = n64_t_otag / 100 / (fps_frames ? fps_frames : 1); n64_t_otag = 0;
        ms_jogo = n64_t_jogo / 100 / (fps_frames ? fps_frames : 1); n64_t_jogo = 0;
        ms_som = n64_t_som / 100 / (fps_frames ? fps_frames : 1); n64_t_som = 0;
        /* contadores do RDP em ciclos de 62,5 MHz -> decimos de ms por quadro */
        ms_rdpclk = rdp_clk_acc / 6250 / (fps_frames ? fps_frames : 1); rdp_clk_acc = 0;
        ms_rdppipe = rdp_pipe_acc / 6250 / (fps_frames ? fps_frames : 1); rdp_pipe_acc = 0;
        ms_rdptmem = rdp_tmem_acc / 6250 / (fps_frames ? fps_frames : 1); rdp_tmem_acc = 0;
        ms_tl = us_tl / 100 / (fps_frames ? fps_frames : 1); us_tl = 0;
        heap_stats_t hs; sys_get_heap_stats(&hs); heap_kb = (uint32_t)(hs.free / 1024);
        uploads_shown = gfx_st_uploads / (fps_frames ? fps_frames : 1); gfx_st_uploads = 0;
#ifndef N64
        { extern unsigned long gfx_st_bgtiles, gfx_st_bgupd, gfx_st_bgrowskip; static unsigned long a, b; unsigned long f = fps_frames ? fps_frames : 1;
          fprintf(stderr, "PLANO blocos/q %lu linhas_puladas(total) %lu atualizados/q %lu prims/q %lu rects/q %lu\n", (gfx_st_bgtiles - a) / f, gfx_st_bgrowskip, (gfx_st_bgupd - b) / f, (unsigned long)prims_shown, rects_shown); a = gfx_st_bgtiles; b = gfx_st_bgupd; }
#endif
        fps_frames = 0; fps_t0 = now;
    }
    joypad_buttons_t jbd = joypad_get_buttons(JOYPAD_PORT_1);
#ifdef SEM_MEDIDOR
    int diag_now = 0;                        /* versao para o console: sem medidor na tela */
#else
    int diag_now = n64_show_diag || (jbd.l && jbd.r && jbd.z);
#endif
    /* v89 (base v78): so dois atalhos.
     * L+R+Z + D-baixo: VSync pelo relogio ou pela tela.  L+R+Z + C-esquerda: pulo de desenho. */
#ifndef SEM_MEDIDOR   /* v149: versao final sem os atalhos de teste (o pulo vem dos gatilhos) */
    {   extern int n64_vsync_timer; static int prev_dd, prev_cl;
        int dd = jbd.l && jbd.r && jbd.z && jbd.d_down;
        if (dd && !prev_dd) n64_vsync_timer ^= 1;
        prev_dd = dd;
        extern int n64_frameskip; int cl = jbd.l && jbd.r && jbd.z && jbd.c_left;
        if (cl && !prev_cl) n64_frameskip = (n64_frameskip + 1) % 8;   /* desl, auto, 55, 50, 45, 40, 35, 30 */
        prev_cl = cl;
        /* v91: L+R+Z + D-esquerda marca linha LIGA no lugar do X, D-direita marca linha DESLIGA,
         * D-cima apaga as linhas desta fase */
        extern void n64_zone_mark(int on); extern void n64_zone_clear(void);
        static int prev_zl, prev_zr, prev_zu;
        int zl = jbd.l && jbd.r && jbd.z && jbd.d_left, zr = jbd.l && jbd.r && jbd.z && jbd.d_right, zu = jbd.l && jbd.r && jbd.z && jbd.d_up;
        if (zl && !prev_zl) n64_zone_mark(1);
        if (zr && !prev_zr) n64_zone_mark(0);
        if (zu && !prev_zu) n64_zone_clear();
        prev_zl = zl; prev_zr = zr; prev_zu = zu;
        extern int n64_audio_on; static int prev_cd; int cd = jbd.l && jbd.r && jbd.z && jbd.c_down;
        if (cd && !prev_cd) n64_audio_on ^= 1;      /* v92: som liga/desliga (para medir) */
        prev_cd = cd;
    }
#endif
#ifdef N64
    {   /* contadores do RDP (relogio, pipeline ocupada, TMEM ocupada): somam e zeram */
        rdp_clk_acc += DPC_CLOCK_R & 0xFFFFFF; rdp_pipe_acc += DPC_PIPE_R & 0xFFFFFF; rdp_tmem_acc += DPC_TMEM_R & 0xFFFFFF;
        DPC_STATUS_R = (1 << 6) | (1 << 7) | (1 << 9);
    }
#endif
    {   /* tempo entre quadros (para estimar a logica do jogo) */
        static uint32_t last_pres; uint32_t nowp = gfx_time_us();
        if (last_pres) { uint32_t d = nowp - last_pres; if (d < 1000000) { frame_acc += d; if (d > pk_frame) pk_frame = d; if (d > 18000) pk_trav++; } }
        { extern unsigned long gfx_st_bgupd; static unsigned long lu; unsigned long du = gfx_st_bgupd - lu; lu = gfx_st_bgupd; if (du > pk_upd) pk_upd = du; }
        last_pres = nowp;
    }
    if (!diag_now) { extern void n64_prof_enable(int on); n64_prof_enable(0); }
    if (diag_now) {
    /* mede quanto o RDP ainda tem de trabalho deste quadro (diagnostico) */
    { uint32_t w0 = gfx_time_us(); rspq_wait(); rdpwait_acc += gfx_time_us() - w0; }
    rdpq_set_scissor(0, 0, GFX_W, GFX_H);
    {   /* textos do medidor: montar o texto custa ~2-3 ms; so remonta quando os numeros
         * mudam (1x por segundo), ao apertar botoes ou a cada 20 quadros, e redesenha a
         * versao pronta nos outros quadros */
        static uint32_t ov_last_btn, ov_last_tick, ov_age;
        extern int n64_frameskip; extern int n64_zn, n64_zone_active; uint32_t btn = ((uint32_t)n64_vsync_timer << 0) | ((uint32_t)n64_frameskip << 1) | ((uint32_t)n64_zn << 4) | ((uint32_t)n64_zone_active << 9) | ((uint32_t)(ov_tick & 0) << 10);
        ov_build = !ov_n || btn != ov_last_btn || ov_tick != ov_last_tick || ++ov_age >= 20;
        if (ov_build) { ov_last_btn = btn; ov_last_tick = ov_tick; ov_age = 0; ov_clear(); }
    }
    /* textos dentro da area segura da TV de tubo (as bordas ficam escondidas) e linhas curtas */
    ov_printf(24, 20, "%lu FPS  q %lu.%lums  esp %lums", (unsigned long)fps_shown,
        (unsigned long)(ms_frame / 10), (unsigned long)(ms_frame % 10), (unsigned long)ms_wait);
    {   extern int n64_frameskip; extern unsigned long n64_skipped; static unsigned long l, shown; static uint32_t lt;
        uint32_t now = (uint32_t)TICKS_TO_MS(get_ticks()); if (now - lt >= 1000) { shown = n64_skipped - l; l = n64_skipped; lt = now; }
        { extern int n64_audio_on; extern uint32_t n64_t_audio; ov_printf(24, 30, "vsync %s  som %s %lu.%lums", n64_vsync_timer ? "relogio" : "tela", n64_audio_on ? "LIG" : "desl", (unsigned long)(n64_t_audio / 1000), (unsigned long)(n64_t_audio / 100 % 10)); }
        static const char* const fsn[8] = { "desl", "auto", "fixo 55", "fixo 50", "fixo 45", "fixo 40", "fixo 35", "fixo 30" };
        ov_printf(24, 40, "pulo %s  pulados/s %lu", fsn[n64_frameskip % 8], shown);
        { extern int n64_mus_dbg[8]; { extern int n64_seq_starts, n64_seq_ticks, n64_seq_notes, n64_seq_on, n64_seq_fail; ov_printf(24, 180, "vinheta ini %d tick %d nt %d on %d f %d", n64_seq_starts, n64_seq_ticks, n64_seq_notes, n64_seq_on, n64_seq_fail);
          extern int n64_sq_dbg[8]; extern short D_8013E1C8[]; extern signed char D_8013E198[];
          { extern void n64_meteor_dbg(int*); int mo[16] = {0}; n64_meteor_dbg(mo); ov_printf(24, 190, "met %d/%d t%d e%d/%d x%d y%d v%d", mo[0], mo[1], mo[2], mo[3], mo[4], mo[5], mo[6], mo[7]); ov_printf(24, 200, "q %08X i%d tx%04X pl%04X n%04X o%04X h%08X b%d", mo[8], mo[9], mo[10] & 0xFFFF, mo[11] & 0xFFFF, mo[12], mo[13], mo[14], mo[15]); } }
        { extern int n64_sd_ok, n64_mv_last, n64_mv_res, n64_mv_errno, n64_mv_heap, n64_mv_ahead; ov_printf(24, 170, "video %d %s adiant %d livre %d", n64_mv_last, n64_mv_res == 1 ? "tocou SD" : n64_mv_res == 2 ? "tocou ROM" : n64_mv_res == -1 ? "nao achou" : n64_mv_res == -2 ? "SEM MEMORIA" : "-", n64_mv_ahead, n64_mv_heap); (void)n64_sd_ok; (void)n64_mv_errno; }
        { extern int n64_dlg_msg, n64_dlg_track; ov_printf(24, 160, "fala %d  trilha %x", n64_dlg_msg, n64_dlg_track & 0xFF); }
        { extern int n64_mus_seeks, n64_mus_late; ov_printf(24, 150, "livre %luKB  pag %lu  pulos %d  atraso %d", (unsigned long)heap_kb, (unsigned long)gfx_st_pagefail, n64_mus_seeks, n64_mus_late); } ov_printf(24, 140, "mus on%d set%d c%d f%d i%d pos%d v%d m%d", n64_mus_dbg[0], n64_mus_dbg[1], n64_mus_dbg[2], n64_mus_dbg[3], n64_mus_dbg[4], n64_mus_dbg[5], n64_mus_dbg[6], n64_mus_dbg[7]); }
        {   typedef struct { signed char st, sub, on; short x, y; } ZL;
            extern ZL n64_zl[]; extern int n64_zn, n64_zone_active, n64_px, n64_py, n64_pst, n64_psub;
            int k = 0;
            { extern void n64_screen_where(int*, int*); int tsa, tsb; n64_screen_where(&tsa, &tsb);
              ov_printf(24, 50, "tela %d-%d fase %d-%d X %d,%d %s", tsa, tsb, n64_pst, n64_psub, n64_px, n64_py, n64_zone_active ? "PULO" : "sem pulo"); }
            for (int i = 0; i < n64_zn && k < 10; i++)
                if (n64_zl[i].st == n64_pst && n64_zl[i].sub == n64_psub)
                    ov_printf(24, 60 + 10 * k++, "%s %d,%d", n64_zl[i].on ? "liga" : "desliga", n64_zl[i].x, n64_zl[i].y);
        }
    }
    { extern void n64_prof_enable(int on); n64_prof_enable(0); }
    ov_render();
    }
    {   /* visualizador das paletas (L+R+Z): linhas 480-487 da VRAM do PS1, ampliadas */
        joypad_buttons_t jb = joypad_get_buttons(JOYPAD_PORT_1);
        if (0 && jb.c_down) {
            extern unsigned short gfx_core_vram_px(int, int);
            rspq_wait();
            uint16_t* fb = (uint16_t*)cur_surf->buffer; int st = cur_surf->stride / 2;
            for (int y = 0; y < 8 * 12 + 8; y++) for (int x = 0; x < 268; x++) fb[(128 + y) * st + 26 + x] = 0x0001;
            for (int r = 0; r < 8; r++) for (int x = 0; x < 256; x++) {
                uint16_t c = gfx_ps1_to_rgba16(gfx_core_vram_px(x, 480 + r), 0) | 1;
                for (int k = 0; k < 11; k++) fb[(132 + r * 12 + k) * st + 32 + x] = c;
            }
            data_cache_hit_writeback(cur_surf->buffer, cur_surf->stride * cur_surf->height);
        }
    }
    cur_mode = -1;
    rdpq_detach_show();
    rdpq_config_disable(AUTOSYNC_ALL);
    dp_pipe = dp_tile = dp_load = 0;
    frame_live = 0;
    presents++;
}

/* v114: depois de algo que usou o RDP por fora (video): esquece o estado guardado */
void n64_gfx_reset_state(void) {
    rspq_wait();
    cur_mode = -1; up_key = 0; tlut_invalidate(); up_pix = NULL; img_pix = NULL; prim_cur = 0xFFFFFFFFu; sc_x0 = -1;
    dp_pipe = dp_tile = dp_load = 1;   /* v155: depois de um video, sincroniza tudo antes do 1o uso */
}

void gfx_scissor(int x0, int y0, int x1, int y1) {
    flush_pending();
    sy_pipe();
    if (test_nopix) { rdpq_set_scissor(0, 0, 1, 1); return; }
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > GFX_W - 1) x1 = GFX_W - 1;
    if (y1 > GFX_H - 1) y1 = GFX_H - 1;
    if (x1 < x0 || y1 < y0) { x0 = y0 = 0; x1 = y1 = -1; }
    if (x0 == sc_x0 && y0 == sc_y0 && x1 == sc_x1 && y1 == sc_y1) return;
    sc_x0 = x0; sc_y0 = y0; sc_x1 = x1; sc_y1 = y1;
    rdpq_set_scissor(x0, y0, x1 + 1, y1 + 1);
}

static color_t c16(uint16_t c) {
    return RGBA32(((c >> 11) & 31) << 3, ((c >> 6) & 31) << 3, ((c >> 1) & 31) << 3, 255);
}

void gfx_fill(int x, int y, int w, int h, uint16_t rgba16) {
    flush_pending();
    sy_pipe();
    if (cur_mode != -2) { rdpq_set_mode_fill(c16(rgba16)); cur_mode = -2; }
    else rdpq_set_fill_color(c16(rgba16));
    rdpq_fill_rectangle(x, y, x + w, y + h);
    drawn();
}

/* cores de mistura de cada modo (registradores do RDP, fora do "modo") */
static void blend_colors(int blend) {
    sy_pipe();
    switch (blend) {
    case -1: break;
    case 0: rdpq_set_fog_color(RGBA32(0, 0, 0, 128)); break;       /* (fundo + frente) / 2 */
    case 1: rdpq_set_fog_color(RGBA32(0, 0, 0, 128)); break;       /* soma: media com frente dobrada */
    case 3: rdpq_set_fog_color(RGBA32(0, 0, 0, 64)); break;        /* fundo + frente/4 (aprox.) */
    default: rdpq_set_fog_color(RGBA32(0, 0, 0, 128)); rdpq_set_blend_color(RGBA32(0, 0, 0, 255)); break;
    }
}

/* modo: fmt (-1 sem textura, 0 CI4, 1 CI8, 2 RGBA16), blend (-1..3), comb (0 cru, 1 flat, 2 shade).
 * Cada combinacao e montada uma vez com a API de modos da libdragon (que recalcula tudo no RSP
 * e e cara); o resultado (registradores SOM e combiner) fica guardado e depois e reaplicado
 * com dois comandos crus. */
static uint64_t mode_som[1024], mode_cc[1024];
static uint8_t mode_ok[1024];
__attribute__((noinline, cold)) static void set_mode_build(int fmt, int blend, int comb, int key);
static void set_mode(int fmt, int blend, int comb) {
    int key = ((fmt + 1) << 8) | ((blend + 1) << 4) | comb;
    if (key == cur_mode) return;
    cur_mode = key;
    gfx_st_modes++;
    sy_pipe();
    if (mode_ok[key]) {
        rdpq_set_other_modes_raw(mode_som[key]);
        rdpq_set_combiner_raw(mode_cc[key]);
        blend_colors(blend);
        return;
    }
    set_mode_build(fmt, blend, comb, key);
}
/* primeira vez de cada combinacao: monta o modo pela libdragon e guarda (raro) */
__attribute__((noinline, cold)) static void set_mode_build(int fmt, int blend, int comb, int key) {
    if (comb == 3) {
        /* modo copia: 4x mais rapido para sprites sem mistura nem tinta (cor 0 transparente) */
        rdpq_set_mode_copy(true);
        rdpq_mode_tlut(fmt == GFX_RGBA16 ? TLUT_NONE : TLUT_RGBA16);
        mode_som[key] = rdpq_get_other_modes_raw();
        mode_cc[key] = rdpq_get_combiner_raw();
        mode_ok[key] = 1;
        return;
    }
    rdpq_set_mode_standard();
    rdpq_mode_filter(FILTER_POINT);
    rdpq_mode_dithering(DITHER_NONE_NONE);
    /* soma (modos 1 e 3): o somador de cores do RDP nao satura (passa do branco e "da a
     * volta", gerando cores erradas). Em vez de somar: a frente e dobrada no combinador
     * (que satura) e depois misturada com o fundo pela media, que nunca estoura. */
    int add = blend == 1 || blend == 3;
    if (fmt >= 0) {
        rdpq_mode_tlut(fmt == GFX_RGBA16 ? TLUT_NONE : TLUT_RGBA16);
        rdpq_mode_alphacompare(1);                 /* texel transparente (cor 0) some */
        if (add)   /* textura * (1 + cor): ate ~1,5x. Acima de 383 o combinador "vira negativo" */
            rdpq_mode_combiner(comb == 2 ? RDPQ_COMBINER1((TEX0, 0, SHADE, TEX0), (0, 0, 0, TEX0))
                                         : RDPQ_COMBINER1((TEX0, 0, PRIM, TEX0), (0, 0, 0, TEX0)));
        else
            rdpq_mode_combiner(comb == 0 ? RDPQ_COMBINER_TEX : comb == 1 ? RDPQ_COMBINER_TEX_FLAT : RDPQ_COMBINER_TEX_SHADE);
    } else {
        rdpq_mode_combiner(comb == 2 ? RDPQ_COMBINER_SHADE : RDPQ_COMBINER_FLAT);   /* soma: cor x1,5 na CPU */
    }
    switch (blend) {
    case -1: break;
    case 0: case 1: case 3:
        rdpq_mode_blender(RDPQ_BLENDER((IN_RGB, FOG_ALPHA, MEMORY_RGB, INV_MUX_ALPHA)));
        break;
    default: /* fundo - frente: o RDP nao subtrai; aproximado escurecendo pela metade */
        rdpq_mode_blender(RDPQ_BLENDER((BLEND_RGB, FOG_ALPHA, MEMORY_RGB, INV_MUX_ALPHA)));
        break;
    }
    blend_colors(blend);
    /* le o modo final (uma vez por combinacao: faz uma sincronizacao completa) */
    mode_som[key] = rdpq_get_other_modes_raw();
    mode_cc[key] = rdpq_get_combiner_raw();
    mode_ok[key] = 1;
}

static void gfx_tri_impl(const GfxVtx* a, const GfxVtx* b, const GfxVtx* c, const GfxTex* t, int gou, int blend, int mod);
static tex_format_t tfmt(int fmt) { return fmt == GFX_CI4 ? FMT_CI4 : fmt == GFX_CI8 ? FMT_CI8 : FMT_RGBA16; }

/* quantos texels cabem na TMEM (com TLUT so metade) */
static int tmem_ok(int fmt, int w, int h) {
    int bytes = fmt == GFX_CI4 ? ((w + 1) / 2) * h : fmt == GFX_CI8 ? w * h : w * h * 2;
    /* linhas alinhadas a 8 bytes na TMEM */
    int row = fmt == GFX_CI4 ? (w + 1) / 2 : fmt == GFX_CI8 ? w : w * 2;
    row = (row + 7) & ~7;
    bytes = row * h;
    return bytes <= (fmt == GFX_RGBA16 ? 4096 : 2048);
}

/* paletas na TMEM: 16 vagas de 16 cores (CI4). Trocar de paleta entre sprites deixa de
 * recarregar a TLUT quando a paleta ja esta numa das vagas. CI8 usa as 256 cores. */
static HOTD uint32_t tslot_key[16], tslot_lru[16], tslot_clock, up_slot;
HOTD unsigned long gfx_st_tlut, gfx_st_modes;
static void tlut_invalidate(void) { for (int i = 0; i < 16; i++) tslot_key[i] = 0; tlut_key_cur = 0; }
static int tlut_slot(const GfxTex* t) {
    if (!t->tlut) return 0;
    if (t->tlut_n > 16) {                                  /* CI8: TLUT inteira */
        if (t->tlut_key != tlut_key_cur) {
            { uint32_t q0 = gfx_time_us(); sy_all(), rdpq_tex_upload_tlut((uint16_t*)t->tlut, 0, t->tlut_n); img_pix = NULL; dp_tile = 1; us_tl += gfx_time_us() - q0; }
            gfx_st_tlut++;
            for (int i = 0; i < 16; i++) tslot_key[i] = 0;
            tlut_key_cur = t->tlut_key;
        }
        return 0;
    }
#ifdef N64_NO_TSLOTS
    if (t->tlut_key != tslot_key[0]) {                     /* modo antigo: 1 paleta por vez */
        { uint32_t q0 = gfx_time_us(); sy_all(), rdpq_tex_upload_tlut((uint16_t*)t->tlut, 0, 16); img_pix = NULL; dp_tile = 1; us_tl += gfx_time_us() - q0; }
        gfx_st_tlut++;
        tslot_key[0] = t->tlut_key; tlut_key_cur = 0;
    }
    return 0;
#endif
    if (tslot_key[up_slot] == t->tlut_key) return (int)up_slot;   /* a mesma da ultima peca (comum) */
    int best = 0;
    for (int i = 0; i < 16; i++) {
        if (tslot_key[i] == t->tlut_key) { tslot_lru[i] = ++tslot_clock; return i; }
        if (tslot_lru[i] < tslot_lru[best]) best = i;
    }
    sy_all(), rdpq_tex_upload_tlut((uint16_t*)t->tlut, best * 16, 16); img_pix = NULL;
    dp_tile = 1;   /* a carga usou o tile 7: o proximo SET_TILE dele precisa de SYNC_TILE (no console) */
    gfx_st_tlut++;
    tslot_key[best] = t->tlut_key; tslot_lru[best] = ++tslot_clock;
    tlut_key_cur = 0;                                      /* a TLUT de 256 (CI8) foi tocada */
    return best;
}

static void upload(const GfxTex* t, int s0, int t0, int s1, int t1) {
    if (test_noup && up_pix) return;
    int slot = tlut_slot(t);
    if (up_pix == t->pix && up_key == t->key && s0 >= (int)up_s0 && t0 >= (int)up_t0 && s1 <= (int)up_s1 && t1 <= (int)up_t1) {
        if (t->fmt == GFX_CI4 && (uint32_t)slot != up_slot) {
            /* mesmo bloco de textura, outra paleta: so troca a paleta do tile */
            int pitch = (((int)(up_s1 - up_s0) + 1) / 2 + 7) & ~7;
            sy_tile();
            RQ8(0x35, ((uint32_t)FMT_CI4 << 19) | ((uint32_t)(pitch / 8) << 9), ((uint32_t)slot << 20) | (1u << 19) | (1u << 9));
            up_slot = (uint32_t)slot;
        }
        return;
    }
    /* sobe um bloco maior que o pedido (sprites vizinhos costumam vir da mesma regiao
     * da textura): menos cargas de textura por quadro */
    {
        int bw = 64, bh = t->fmt == GFX_CI4 ? 64 : 32;
        int bs0 = s0 & ~15, bt0 = t0 & ~15, bs1 = bs0 + bw, bt1 = bt0 + bh;
        if (bs1 > 256) bs1 = 256;
        if (bt1 > 256) bt1 = 256;
        if (s1 <= bs1 && t1 <= bt1) { s0 = bs0; t0 = bt0; s1 = bs1; t1 = bt1; }
    }
    {   /* carga crua (sem o carregador da libdragon, que reconfigura tudo a cada chamada) */
        uint32_t q0 = gfx_time_us();
        tex_format_t lf; int ls0 = s0, ls1 = s1, rowbytes, iw;
        if (t->fmt == GFX_CI4) {
            s0 &= ~1; s1 = (s1 + 1) & ~1; if (s1 > 256) s1 = 256;
            lf = FMT_CI8; ls0 = s0 / 2; ls1 = s1 / 2; rowbytes = (s1 - s0) / 2; iw = t->stride;
        } else if (t->fmt == GFX_CI8) { lf = FMT_CI8; rowbytes = s1 - s0; iw = t->stride; ls0 = s0; ls1 = s1; }
        else { lf = FMT_RGBA16; rowbytes = (s1 - s0) * 2; iw = t->stride / 2; ls0 = s0; ls1 = s1; }
        int pitch = (rowbytes + 7) & ~7;
        if (img_pix != t->pix || img_fmt != (int)lf) {
            sy_pipe();
            RQ8(0x3D, ((uint32_t)lf << 19) | (uint32_t)((iw - 1) & 0x3FF) | ((uint32_t)((t->h - 1) & 0x1FF) << 10),
                (PhysicalAddr(t->pix) & 0x1FFFFFF) | ((uint32_t)(((t->h - 1) >> 9) & 1) << 31));
            img_pix = t->pix; img_fmt = (int)lf;
        }
        sy_tile();
        RQ8(0x35, ((uint32_t)lf << 19) | ((uint32_t)(pitch / 8) << 9), (1u << 24) | (1u << 19) | (1u << 9));
        sy_load();
        RQ8(0x34, ((uint32_t)(ls0 * 4) << 12) | (uint32_t)(t0 * 4), (1u << 24) | ((uint32_t)(ls1 * 4 - 4) << 12) | (uint32_t)(t1 * 4 - 4));
        dp_tile = 1;   /* LOAD_TILE usou o tile 7: SET_TILE seguinte precisa de SYNC_TILE no hardware real */
        RQ8(0x35, ((uint32_t)tfmt(t->fmt) << 19) | ((uint32_t)(pitch / 8) << 9), ((uint32_t)slot << 20) | (1u << 19) | (1u << 9));
        RQ8(0x32, ((uint32_t)(s0 * 4) << 12) | (uint32_t)(t0 * 4), ((uint32_t)(s1 * 4 - 4) << 12) | (uint32_t)(t1 * 4 - 4));
        us_up += gfx_time_us() - q0;
    }
    /* textura de 16 bits pode passar de 2 KB e ocupar a metade de cima da TMEM, onde
     * fica a paleta (TLUT): as paletas precisam ser recarregadas */
    if (t->fmt == GFX_RGBA16) tlut_invalidate();
    gfx_st_uploads++;
    up_pix = t->pix; up_key = t->key; up_s0 = s0; up_t0 = t0; up_s1 = s1; up_t1 = t1; up_slot = (uint32_t)slot;
}

static uint8_t dbl(uint8_t c) { return c >= 128 ? 255 : (uint8_t)(c * 2); }
static int is_add(int blend) { return blend == 1 || blend == 3; }
/* cor "prim": so reenvia quando muda (cada comando custa no N64) */
static void set_prim(uint8_t r, uint8_t g, uint8_t b) {
    uint32_t k = ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
    if (k == prim_cur) return;
    prim_cur = k;
    sy_pipe();
    rdpq_set_prim_color(RGBA32(r, g, b, 255));
}
static uint8_t x15(uint8_t c) { int v = c + c / 2; return v > 255 ? 255 : (uint8_t)v; }   /* cor x1,5 */
static uint8_t addk(uint8_t c) { return c > 136 ? 136 : c; }   /* fator da soma texturizada (1 + c/255 <= ~1,53) */
/* cor de "prim" para os modos de soma texturizados */
static void add_prim(int comb, uint8_t r, uint8_t g, uint8_t b) {
    if (comb == 0) set_prim(128, 128, 128);
    else set_prim(addk(r), addk(g), addk(b));
}

/* retangulo pendente: sprites vizinhos (mesma textura/paleta/modo, coordenadas continuas
 * dentro do bloco ja carregado na TMEM) viram um retangulo so */
static HOTD struct { int on, x, y, w, h, u, v; } pend;
HOTD unsigned long gfx_st_rects;
/* texture rectangle cru (tile 0). Copia (modo 3): canto final incluso e passo 4 texels */
static void texrect_raw(int x0, int y0, int x1, int y1, int s, int t) {
    int dsdx = 1024;
    if (x0 < 0) { s -= x0; x0 = 0; }
    if (y0 < 0) { t -= y0; y0 = 0; }
    if (x1 > 1023) x1 = 1023;
    if (y1 > 1023) y1 = 1023;
    if (x1 <= x0 || y1 <= y0) return;
    uint32_t X1 = (uint32_t)x1 * 4, Y1 = (uint32_t)y1 * 4;
    if ((cur_mode & 0xF) == 3 && cur_mode > 0) { X1 -= 4; Y1 -= 4; dsdx = 4096; }
    rspq_write(RDPQ_OVL_ID, 0x24, (X1 << 12) | Y1, ((uint32_t)x0 * 4 << 12) | (uint32_t)y0 * 4,
               ((uint32_t)(s * 32) << 16) | (uint32_t)(t * 32 & 0xFFFF), ((uint32_t)dsdx << 16) | 1024u);
    drawn();
}
static void flush_pending(void) {
    if (!pend.on) return;
    pend.on = 0;
    gfx_st_rects++;
    texrect_raw(pend.x, pend.y, pend.x + pend.w, pend.y + pend.h, pend.u, pend.v);
}
/* a paleta/bloco que o tile atual usa servem para esta textura? */
static int tile_matches(const GfxTex* t, int u, int v, int w, int h) {
    if (up_pix != t->pix || up_key != t->key) return 0;
    if (u < (int)up_s0 || v < (int)up_t0 || u + w > (int)up_s1 || v + h > (int)up_t1) return 0;
    if (t->tlut) {
        if (t->tlut_n > 16) return t->tlut_key == tlut_key_cur;
        return t->tlut_key == tslot_key[up_slot];
    }
    return 1;
}

__attribute__((noinline, cold)) static void rect_flat(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b, int blend);
static void rect_textured(int x, int y, int w, int h, int u, int v, const GfxTex* t,
              uint8_t r, uint8_t g, uint8_t b, int blend, int mod);
static void gfx_rect_impl(int x, int y, int w, int h, int u, int v, const GfxTex* t,
              uint8_t r, uint8_t g, uint8_t b, int blend, int mod) {
    if (w <= 0 || h <= 0) return;
    if (!t) { rect_flat(x, y, w, h, r, g, b, blend); return; }
    rect_textured(x, y, w, h, u, v, t, r, g, b, blend, mod);
}
/* retangulo de cor lisa (fades, caixas): bem menos comum que os texturizados */
__attribute__((noinline, cold)) static void rect_flat(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b, int blend) {
    {
        flush_pending();
        set_mode(-1, blend, 1);
        if (is_add(blend)) set_prim(x15(r), x15(g), x15(b));
        else set_prim(r, g, b);
        if (blend == 2) {
            /* subtracao (escurecimento de tela, fades): o RDP nao subtrai; escurece na
             * proporcao da cor (fundo * (1 - cor)), parecido no resultado */
            int k = (r + g + b) / 3;
            sy_pipe();
            rdpq_set_fog_color(RGBA32(0, 0, 0, k > 255 ? 255 : k));
        }
        rdpq_fill_rectangle(x, y, x + w, y + h);
        drawn();
        return;
    }
}
__attribute__((noinline, cold)) static void rect_bands(int x, int y, int w, int h, int u, int v, const GfxTex* t, int band);
static void rect_textured(int x, int y, int w, int h, int u, int v, const GfxTex* t,
              uint8_t r, uint8_t g, uint8_t b, int blend, int mod) {
    int neutral = r == 128 && g == 128 && b == 128;
    int comb = (!mod || neutral) ? 0 : 1;
    if (comb == 0 && blend == -1 && !test_nopix) comb = 3;   /* modo copia */
    int key = ((t->fmt + 1) << 8) | ((blend + 1) << 4) | comb;
    /* cor prim exigida (ou nenhuma) */
    uint32_t need = 0xFFFFFFFFu;
    if (is_add(blend)) need = comb == 0 ? 0x808080u : ((uint32_t)addk(r) << 16) | ((uint32_t)addk(g) << 8) | addk(b);
    else if (comb == 1) need = ((uint32_t)dbl(r) << 16) | ((uint32_t)dbl(g) << 8) | dbl(b);
    /* emenda no pendente? */
    if (pend.on && key == cur_mode && (need == 0xFFFFFFFFu || need == prim_cur) &&
        y == pend.y && h == pend.h && v == pend.v && x == pend.x + pend.w && u == pend.u + pend.w &&
        u + w <= 256 && tile_matches(t, u, v, w, h)) {
        pend.w += w;
        return;
    }
    flush_pending();
    set_mode(t->fmt, blend, comb);
    if (is_add(blend)) add_prim(comb, r, g, b);
    else if (comb == 1) set_prim(dbl(r), dbl(g), dbl(b));
    /* textura maior que a TMEM: desenha em faixas */
    int band = h;
    while (band > 1 && !tmem_ok(t->fmt, w, band)) band >>= 1;
    if (!tmem_ok(t->fmt, w, band)) return;            /* largura demais (nao acontece no MMX4) */
    if (band == h && u + w <= 256 && v + h <= 256) {
        upload(t, u, v, u + w, v + h);
        pend.on = 1; pend.x = x; pend.y = y; pend.w = w; pend.h = h; pend.u = u; pend.v = v;
        return;
    }
    rect_bands(x, y, w, h, u, v, t, band);
}
/* textura maior que a TMEM ou que da a volta na pagina: em faixas (raro) */
__attribute__((noinline, cold)) static void rect_bands(int x, int y, int w, int h, int u, int v, const GfxTex* t, int band) {
    for (int j = 0; j < h; j += band) {
        int bh = j + band > h ? h - j : band;
        int vv = (v + j) & 255;
        if (u + w > 256 || vv + bh > 256) continue;   /* volta da textura: raro, ignorado */
        upload(t, u, vv, u + w, vv + bh);
        gfx_st_rects++;
        texrect_raw(x, y + j, x + w, y + j + bh, u, vv);
    }
}

/* triangulo com textura em ponto flutuante. Se a regiao da textura que ele usa nao cabe
 * na TMEM (4 KB), divide em 4 triangulos pelos pontos medios das arestas (o mapeamento e
 * linear, entao a imagem fica identica) ate caber. Antes o triangulo era simplesmente
 * descartado: pecas grandes giradas/esticadas (braco do chefe, blocos de gelo, chao em
 * rampa) piscavam nos quadros em que passavam do limite. */
typedef struct { float x, y, u, v, r, g, b; } FV;
unsigned long n64_drop_uv, n64_drop_tmem, n64_drop_rect;
static void tri_tex_rec(const FV* a, const FV* b, const FV* c, const GfxTex* t, int comb, int blend,
                        uint8_t pr, uint8_t pg, uint8_t pb, int depth) {
    const FV* v[3] = {a, b, c};
    float mu0 = a->u, mu1 = a->u, mv0 = a->v, mv1 = a->v;
    for (int i = 1; i < 3; i++) {
        if (v[i]->u < mu0) mu0 = v[i]->u; if (v[i]->u > mu1) mu1 = v[i]->u;
        if (v[i]->v < mv0) mv0 = v[i]->v; if (v[i]->v > mv1) mv1 = v[i]->v;
    }
    int u0 = (int)floorf(mu0), v0 = (int)floorf(mv0), u1 = (int)floorf(mu1) + 1, v1 = (int)floorf(mv1) + 1;
    if (u0 < 0) u0 = 0;
    if (v0 < 0) v0 = 0;
    if (u1 > 256) u1 = 256;
    if (v1 > 256) v1 = 256;
    if (u1 <= u0 || v1 <= v0) { n64_drop_uv++; return; }
    if (!tmem_ok(t->fmt, u1 - u0, v1 - v0)) {
        if (depth >= 6) { n64_drop_tmem++; return; }
        FV ab = {(a->x + b->x) * .5f, (a->y + b->y) * .5f, (a->u + b->u) * .5f, (a->v + b->v) * .5f, (a->r + b->r) * .5f, (a->g + b->g) * .5f, (a->b + b->b) * .5f};
        FV bc = {(b->x + c->x) * .5f, (b->y + c->y) * .5f, (b->u + c->u) * .5f, (b->v + c->v) * .5f, (b->r + c->r) * .5f, (b->g + c->g) * .5f, (b->b + c->b) * .5f};
        FV ca = {(c->x + a->x) * .5f, (c->y + a->y) * .5f, (c->u + a->u) * .5f, (c->v + a->v) * .5f, (c->r + a->r) * .5f, (c->g + a->g) * .5f, (c->b + a->b) * .5f};
        tri_tex_rec(a, &ab, &ca, t, comb, blend, pr, pg, pb, depth + 1);
        tri_tex_rec(&ab, b, &bc, t, comb, blend, pr, pg, pb, depth + 1);
        tri_tex_rec(&ca, &bc, c, t, comb, blend, pr, pg, pb, depth + 1);
        tri_tex_rec(&ab, &bc, &ca, t, comb, blend, pr, pg, pb, depth + 1);
        return;
    }
    set_mode(t->fmt, blend, comb);
    upload(t, u0, v0, u1, v1);
    if (comb == 2) {
        float f[3][9];
        int ad = is_add(blend);
        for (int i = 0; i < 3; i++) {
            uint8_t r = (uint8_t)(v[i]->r + .5f), g = (uint8_t)(v[i]->g + .5f), bb = (uint8_t)(v[i]->b + .5f);
            f[i][0] = v[i]->x; f[i][1] = v[i]->y;
            f[i][2] = (ad ? addk(r) : dbl(r)) / 255.0f; f[i][3] = (ad ? addk(g) : dbl(g)) / 255.0f;
            f[i][4] = (ad ? addk(bb) : dbl(bb)) / 255.0f; f[i][5] = 1.0f;
            f[i][6] = v[i]->u; f[i][7] = v[i]->v; f[i][8] = 1.0f;
        }
        rdpq_triangle(&TRIFMT_SHADE_TEX, f[0], f[1], f[2]); drawn();
    } else {
        if (is_add(blend)) add_prim(comb, pr, pg, pb);
        else if (comb == 1) set_prim(dbl(pr), dbl(pg), dbl(pb));
        float f[3][5];
        for (int i = 0; i < 3; i++) { f[i][0] = v[i]->x; f[i][1] = v[i]->y; f[i][2] = v[i]->u; f[i][3] = v[i]->v; f[i][4] = 1.0f; }
        rdpq_triangle(&TRIFMT_TEX, f[0], f[1], f[2]); drawn();
    }
}
static void gfx_tri_impl(const GfxVtx* a, const GfxVtx* b, const GfxVtx* c, const GfxTex* t,
             int gou, int blend, int mod) {
    flush_pending();
    const GfxVtx* v[3] = {a, b, c};
    if (!t) {
        if (gou) {
            set_mode(-1, blend, 2);
            float f[3][6];
            for (int i = 0; i < 3; i++) {
                f[i][0] = v[i]->x; f[i][1] = v[i]->y;
                int ad = is_add(blend);
                f[i][2] = (ad ? x15(v[i]->r) : v[i]->r) / 255.0f; f[i][3] = (ad ? x15(v[i]->g) : v[i]->g) / 255.0f;
                f[i][4] = (ad ? x15(v[i]->b) : v[i]->b) / 255.0f; f[i][5] = 1.0f;
            }
            rdpq_triangle(&TRIFMT_SHADE, f[0], f[1], f[2]); drawn();
        } else {
            set_mode(-1, blend, 1);
            if (is_add(blend)) set_prim(x15(a->r), x15(a->g), x15(a->b));
            else set_prim(a->r, a->g, a->b);
            float f[3][2];
            for (int i = 0; i < 3; i++) { f[i][0] = v[i]->x; f[i][1] = v[i]->y; }
            rdpq_triangle(&TRIFMT_FILL, f[0], f[1], f[2]); drawn();
        }
        return;
    }
    FV fa = {a->x, a->y, a->u, a->v, a->r, a->g, a->b}, fb = {b->x, b->y, b->u, b->v, b->r, b->g, b->b}, fc = {c->x, c->y, c->u, c->v, c->r, c->g, c->b};
    int neutral = a->r == 128 && a->g == 128 && a->b == 128 && !gou;
    int comb = !mod || neutral ? 0 : gou ? 2 : 1;
    tri_tex_rec(&fa, &fb, &fc, t, comb, blend, a->r, a->g, a->b, 0);
}

static void gfx_rect_scaled_impl(int x0, int y0, int x1, int y1, int s0, int t0, int s1, int t1,
                                 const GfxTex* t, uint8_t r, uint8_t g, uint8_t b, int blend, int mod) {
    flush_pending();
    /* texels usados: o lado de chegada (exclusivo) nao entra */
    int ulo = s1 < s0 ? s1 + 1 : s0, uhi = s1 < s0 ? s0 + 1 : s1;
    int vlo = t1 < t0 ? t1 + 1 : t0, vhi = t1 < t0 ? t0 + 1 : t1;
    if (ulo < 0) ulo = 0;
    if (vlo < 0) vlo = 0;
    if (uhi > 256) uhi = 256;
    if (vhi > 256) vhi = 256;
    if (uhi <= ulo || vhi <= vlo) n64_drop_rect++;
    if (uhi <= ulo || vhi <= vlo || !tmem_ok(t->fmt, uhi - ulo, vhi - vlo)) {
        GfxVtx v[4] = {{x0, y0, s0, t0, r, g, b}, {x1, y0, s1, t0, r, g, b}, {x0, y1, s0, t1, r, g, b}, {x1, y1, s1, t1, r, g, b}};
        gfx_tri_impl(&v[0], &v[1], &v[2], t, 0, blend, mod);
        gfx_tri_impl(&v[1], &v[2], &v[3], t, 0, blend, mod);
        return;
    }
    int neutral = r == 128 && g == 128 && b == 128;
    int comb = (!mod || neutral) ? 0 : 1;
    set_mode(t->fmt, blend, comb);
    if (is_add(blend)) add_prim(comb, r, g, b);
    else if (comb == 1) set_prim(dbl(r), dbl(g), dbl(b));
    upload(t, ulo, vlo, uhi, vhi);
    rdpq_texture_rectangle_scaled(TILE0, x0, y0, x1, y1, s0, t0, s1, t1);
    drawn();
}
void gfx_rect_scaled(int x0, int y0, int x1, int y1, int s0, int t0, int s1, int t1,
                     const GfxTex* t, uint8_t r, uint8_t g, uint8_t b, int blend, int mod) {
    if (n64_test_mode == 3 && x1 - x0 == (s1 > s0 ? s1 - s0 : s0 - s1) && y1 - y0 == (t1 > t0 ? t1 - t0 : t0 - t1)) {
        gfx_rect(x0, y0, x1 - x0, y1 - y0, s1 > s0 ? s0 : s1 + 1, t1 > t0 ? t0 : t1 + 1, t, r, g, b, blend, mod);   /* so medida: sai sem espelhar */
        return;
    }
    T0; gfx_rect_scaled_impl(x0, y0, x1, y1, s0, t0, s1, t1, t, r, g, b, blend, mod); T1;
}

void gfx_blit16(int x, int y, int w, int h, const uint16_t* pix, int stride) {
    flush_pending();
    /* pix e temporario (a camada 1 libera logo depois): espera o RDP terminar */
    data_cache_hit_writeback(pix, (unsigned long)stride * h * 2);
    surface_t surf = surface_make((void*)pix, FMT_RGBA16, (uint16_t)w, (uint16_t)h, (uint16_t)(stride * 2));
    ld_begin();
    rdpq_set_mode_copy(false);
    cur_mode = -1; up_key = 0; up_pix = NULL; img_pix = NULL; prim_cur = 0xFFFFFFFFu; sc_x0 = -1;
    rdpq_tex_blit(&surf, x, y, NULL);
    ld_end();
    rspq_wait();
}

/* ---------------- planos de cenario (ver gfx_core.c) ---------------- */
int gfx_heap_free_kb(void) { heap_stats_t hs; sys_get_heap_stats(&hs); return (int)(hs.free / 1024); }
static surface_t plane_surf;
/* passa a desenhar dentro da imagem do plano (512x256 RGBA16) */
unsigned long gfx_st_sessions;
void gfx_plane_update_begin(uint16_t* pix, int w, int h) {
    gfx_st_sessions++;
    flush_pending();
    plane_surf = surface_make(pix, FMT_RGBA16, (uint16_t)w, (uint16_t)h, (uint16_t)(w * 2));
    ld_begin();
    rdpq_attach(&plane_surf, NULL);
    ld_end();
    sc_x0 = -1;
}
/* sessao de redesenho dos planos no comeco do quadro, antes de prender a tela, SEM
 * attach/detach: o detach faz SYNC_FULL, e o RSP so passa de um SYNC_FULL depois que o RDP
 * terminou o anterior (o do fim do quadro passado). Isso fazia a CPU esperar o RDP acabar o
 * quadro anterior inteiro antes de comecar o novo (perfil no console: ~15 ms em
 * rspq_next_buffer). Aqui so troca a imagem de destino com SYNC_PIPE: o RDP executa em
 * ordem, e as escritas terminam antes dos comandos seguintes. */
void gfx_plane_session_begin(uint16_t* pix, int w, int h) {
    flush_pending();
    sy_all();
    plane_surf = surface_make(pix, FMT_RGBA16, (uint16_t)w, (uint16_t)h, (uint16_t)(w * 2));
    rdpq_set_color_image(&plane_surf);
    cur_mode = -1; sc_x0 = -1;
}
void gfx_plane_session_end(void) {
    flush_pending();
    dp_pipe = dp_tile = dp_load = 1;
    sy_all();                              /* antes de trocar para a tela (gfx_frame_begin) */
    up_key = 0; up_pix = NULL; img_pix = NULL; sc_x0 = -1;
}
/* troca para outra imagem de plano dentro da mesma sessao (sem o sync completo do
 * detach/attach: o RDP segue em ordem; imagens diferentes, sem conflito) */
void gfx_plane_update_switch(uint16_t* pix, int w, int h) {
    flush_pending();
    plane_surf = surface_make(pix, FMT_RGBA16, (uint16_t)w, (uint16_t)h, (uint16_t)(w * 2));
    sy_pipe();
    rdpq_set_color_image(&plane_surf);
    sc_x0 = -1;
}
/* bloco 16x16 transparente (alfa 0) */
void gfx_plane_clear_tile(int x, int y) {
    sy_pipe();
    if (cur_mode != -3) { rdpq_set_mode_fill(RGBA32(0, 0, 0, 0)); cur_mode = -3; }
    rdpq_fill_rectangle(x, y, x + 16, y + 16);
    drawn();
}
/* bloco 16x16 da textura (copia; o texel transparente fica com o alfa 0 da limpeza) */
void gfx_plane_blit_tile(int x, int y, const GfxTex* t, int u, int v) {
    set_mode(t->fmt, -1, 3);
    upload(t, u, v, u + 16, v + 16);
    texrect_raw(x, y, x + 16, y + 16, u, v);
}
/* volta a desenhar na tela */
void gfx_plane_update_end(void) {
    ld_begin();
    rdpq_detach();
    ld_end();
    dp_pipe = dp_tile = dp_load = 0;      /* o detach fez sync completo */
    sc_x0 = -1;
}
/* desenha a regiao [sx0,sx1)x[sy0,sy1) da tela com a imagem do plano a partir de (px0,py0),
 * dando a volta em 512x256; blocos de 64x32 (4 KB, a TMEM inteira) em modo copia */
/* occ: pedacos 64x32 sem nenhum bloco nao sao carregados nem desenhados (sao transparentes) */
void gfx_plane_draw_occ(const uint16_t* pix, int pw, int ph, int sx0, int sy0, int sx1, int sy1, int px0, int py0, const uint8_t* occ);
void gfx_plane_draw(const uint16_t* pix, int pw, int ph, int sx0, int sy0, int sx1, int sy1, int px0, int py0) {
    gfx_plane_draw_occ(pix, pw, ph, sx0, sy0, sx1, sy1, px0, py0, NULL);
}
void gfx_plane_draw_occ(const uint16_t* pix, int pw, int ph, int sx0, int sy0, int sx1, int sy1, int px0, int py0, const uint8_t* occ) {
    T0;
    flush_pending();
    set_mode(GFX_RGBA16, -1, 3);
    for (int y = sy0; y < sy1; ) {
        int py = (py0 + (y - sy0)) % ph, bt0 = py & ~31, bt1 = bt0 + 32 > ph ? ph : bt0 + 32, rows = bt1 - py;
        if (rows > sy1 - y) rows = sy1 - y;
        for (int x = sx0; x < sx1; ) {
            int px = (px0 + (x - sx0)) % pw, bs0 = px & ~63, bs1 = bs0 + 64 > pw ? pw : bs0 + 64, cols = bs1 - px;
            if (cols > sx1 - x) cols = sx1 - x;
            if (occ && !occ[(bt0 >> 5) * 6 + (bs0 >> 6)]) { x += cols; continue; }   /* pedaco vazio */
            uint32_t pitch = (uint32_t)(bs1 - bs0) * 2;
            if (img_pix != pix || img_fmt != (int)FMT_RGBA16) {
                sy_pipe();
                RQ8(0x3D, ((uint32_t)FMT_RGBA16 << 19) | (uint32_t)(pw - 1) | ((uint32_t)(ph - 1) << 10), PhysicalAddr(pix) & 0x1FFFFFF);
                img_pix = pix; img_fmt = (int)FMT_RGBA16;
            }
            sy_tile();
            RQ8(0x35, ((uint32_t)FMT_RGBA16 << 19) | ((pitch / 8) << 9), (1u << 24) | (1u << 19) | (1u << 9));
            sy_load();
            RQ8(0x34, ((uint32_t)(bs0 * 4) << 12) | (uint32_t)(bt0 * 4), (1u << 24) | ((uint32_t)(bs1 * 4 - 4) << 12) | (uint32_t)(bt1 * 4 - 4));
            RQ8(0x35, ((uint32_t)FMT_RGBA16 << 19) | ((pitch / 8) << 9), (1u << 19) | (1u << 9));
            RQ8(0x32, ((uint32_t)(bs0 * 4) << 12) | (uint32_t)(bt0 * 4), ((uint32_t)(bs1 * 4 - 4) << 12) | (uint32_t)(bt1 * 4 - 4));
            texrect_raw(x, y, x + cols, y + rows, px, py);
            gfx_st_uploads++;
            x += cols;
        }
        y += rows;
    }
    up_pix = NULL; up_key = 0;            /* o tile 0 e a TMEM inteira mudaram */
    tlut_invalidate();
    T1;
}

/* v109: plano em CI8 por pedacos de 64x32 (2 KB) + TLUT da camada (256 cores), modo copia */
void gfx_plane_draw_ci8(uint8_t* const* ck, const uint16_t* tlut, int pw, int ph, int sx0, int sy0, int sx1, int sy1, int px0, int py0, const uint8_t* occ) {
    T0;
    flush_pending();
    set_mode(GFX_CI8, -1, 3);
    sy_all(); rdpq_tex_upload_tlut((uint16_t*)tlut, 0, 256); img_pix = NULL; dp_tile = 1;
    gfx_st_tlut++;
    for (int y = sy0; y < sy1; ) {
        int py = (py0 + (y - sy0)) % ph, bt0 = py & ~31, bt1 = bt0 + 32 > ph ? ph : bt0 + 32, rows = bt1 - py;
        if (rows > sy1 - y) rows = sy1 - y;
        for (int x = sx0; x < sx1; ) {
            int px = (px0 + (x - sx0)) % pw, bs0 = px & ~63, bs1 = bs0 + 64 > pw ? pw : bs0 + 64, cols = bs1 - px;
            if (cols > sx1 - x) cols = sx1 - x;
            int ci = (bt0 >> 5) * 6 + (bs0 >> 6);
            const uint8_t* c = ck[ci];
            if ((occ && !occ[ci]) || !c) { x += cols; continue; }   /* pedaco vazio */
            sy_pipe();
            RQ8(0x3D, ((uint32_t)FMT_CI8 << 19) | 63u | (31u << 10), PhysicalAddr(c) & 0x1FFFFFF);
            img_pix = NULL;
            sy_tile();
            RQ8(0x35, ((uint32_t)FMT_CI8 << 19) | (8u << 9), (1u << 24) | (1u << 19) | (1u << 9));
            sy_load();
            RQ8(0x34, 0, (1u << 24) | ((63u * 4) << 12) | (31u * 4));
            dp_tile = 1;
            RQ8(0x35, ((uint32_t)FMT_CI8 << 19) | (8u << 9), (1u << 19) | (1u << 9));
            RQ8(0x32, 0, ((63u * 4) << 12) | (31u * 4));
            texrect_raw(x, y, x + cols, y + rows, px - bs0, py - bt0);
            gfx_st_uploads++;
            x += cols;
        }
        y += rows;
    }
    up_pix = NULL; up_key = 0;
    tlut_invalidate();
    T1;
}

void gfx_rect(int x, int y, int w, int h, int u, int v, const GfxTex* t,
              uint8_t r, uint8_t g, uint8_t b, int blend, int mod) { T0; gfx_rect_impl(x, y, w, h, u, v, t, r, g, b, blend, mod); T1; }
void gfx_tri(const GfxVtx* a, const GfxVtx* b, const GfxVtx* c, const GfxTex* t,
             int gou, int blend, int mod) { T0; gfx_tri_impl(a, b, c, t, gou, blend, mod); T1; }

/* Se o jogo ficar muito tempo sem mostrar quadro (travado em algum laco que chama VSync),
 * mostra uma tela com o estado, para diagnostico. Chamado por Psyz_VideoVSync. */
extern uint32_t dbg_last_kind, dbg_last_size, dbg_loads;
extern unsigned char D_801406AC;
static uint32_t stall_vsyncs, last_presents;
void n64_gfx_vsync_check(void) {
    if (presents != last_presents) { last_presents = presents; stall_vsyncs = 0; return; }
    if (++stall_vsyncs < 120 || (stall_vsyncs % 30) != 0 || !n64_gfx_started || frame_live) return;
    surface_t* s = display_get();
    rdpq_config_enable(AUTOSYNC_ALL);
    rdpq_attach(s, NULL);
    rdpq_set_mode_fill(RGBA32(0, 0, 40, 255));
    rdpq_fill_rectangle(0, 0, GFX_W, GFX_H);
    rdpq_text_printf(NULL, 1, 8, 20, "JOGO SEM DESENHAR HA %lu VSYNCS", (unsigned long)stall_vsyncs);
    rdpq_text_printf(NULL, 1, 8, 34, "cd estado %02X  cargas %lu", (unsigned)D_801406AC, (unsigned long)dbg_loads);
    rdpq_text_printf(NULL, 1, 8, 48, "ultimo bloco %lX tam %lX", (unsigned long)dbg_last_kind, (unsigned long)dbg_last_size);
    rdpq_detach_show();
    rdpq_config_disable(AUTOSYNC_ALL);
    cur_mode = -1; up_key = 0; tlut_invalidate(); up_pix = NULL; img_pix = NULL; prim_cur = 0xFFFFFFFFu; sc_x0 = -1;
}

/* tempo de cada etapa do laco principal do jogo (marcas n64_bc em 2824.c): guarda o
 * maior tempo de cada etapa nos ultimos 10 s, para achar o que deixa um quadro lento */
static uint32_t seg_cur[32], seg_hist[10][32]; static int seg_hi, seg_last = -1;
static uint32_t seg_t0;
void n64_bc(int id) {
    uint32_t now = gfx_time_us();
    if (seg_last >= 0 && seg_last < 32 && seg_last != 1) {     /* 1->2 = espera do VSync */
        uint32_t d = now - seg_t0;
        if (d < 1000000 && d > seg_cur[seg_last]) seg_cur[seg_last] = d;
    }
    seg_last = id; seg_t0 = now;
}
static void seg_window(void) {
    for (int i = 0; i < 32; i++) { seg_hist[seg_hi][i] = seg_cur[i]; seg_cur[i] = 0; }
    seg_hi = (seg_hi + 1) % 10;
    uint32_t mx[32];
    for (int i = 0; i < 32; i++) { mx[i] = 0; for (int h = 0; h < 10; h++) if (seg_hist[h][i] > mx[i]) mx[i] = seg_hist[h][i]; }
    for (int k = 0; k < 3; k++) {
        int b = 0; for (int i = 1; i < 32; i++) if (mx[i] > mx[b]) b = i;
        seg_show_id[k] = (uint32_t)b; seg_show_us[k] = mx[b]; mx[b] = 0;
    }
}
