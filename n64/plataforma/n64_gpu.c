// Plataforma N64 do PSY-Z: video. Etapa 1 = nao desenha nada (base: headless.c do
// PSY-Z), so mantem o ritmo de 60 quadros por segundo. A traducao para o RDP vem depois.
#include <libdragon.h>
#include <psyz.h>
#include <stdbool.h>
#include <string.h>
#include "../internal.h"

#define RECT PS1_RECT
#include "libgpu.h"
#include "../draw.h"
#undef RECT

#define TEXTURED 0x04
#define EXTRA_VERTEX 0x08
#define GOURAUD 0x10
#define TRIANGLE 0x20

static PsyzVsyncMode vsync_mode = PSYZ_VSYNC_AUTO;
static PsyzDitherMode dither_mode = PSYZ_DITHER_AUTO;
static PsyzAspectMode aspect_mode = PSYZ_ASPECT_DISPLAY;
static uint32_t last_vsync_ms;
static PsyzVideoStats stats = {0};
static uint64_t next_frame_us;

int n64_vsync_timer = 1;
/* v91: linhas invisiveis do pulo de desenho. Cada linha e uma posicao X na fase; vale o tipo
 * da linha mais proxima que ficou para tras (a esquerda) do X: depois de uma linha "liga" o
 * pulo fica ativo, depois de uma "desliga" fica parado. Funciona tambem ao voltar do checkpoint.
 * Numa fase sem linhas o pulo vale em todo lugar (como antes). */
typedef struct { signed char st, sub, on; short x, y; } ZoneLine;
ZoneLine n64_zl[24]; int n64_zn;
int n64_zone_active = 1, n64_px, n64_py, n64_pst, n64_psub;
extern void n64_player_where(int*, int*, int*, int*);
void n64_zone_mark(int on) {
    if (n64_zn >= 24) return;
    ZoneLine* z = &n64_zl[n64_zn++];
    z->st = (signed char)n64_pst; z->sub = (signed char)n64_psub; z->on = (signed char)on; z->x = (short)n64_px; z->y = (short)n64_py;
}
void n64_zone_clear(void) {           /* apaga as linhas da fase atual */
    int j = 0;
    for (int i = 0; i < n64_zn; i++) if (!(n64_zl[i].st == n64_pst && n64_zl[i].sub == n64_psub)) n64_zl[j++] = n64_zl[i];
    n64_zn = j;
}
/* v147: gatilhos fixos de velocidade, marcados no console. Ao cruzar a linha (em qualquer
 * direcao) o pulo de desenho passa para o modo da linha. Ao entrar numa fase/parte, ou ao
 * reaparecer longe (checkpoint), vale a ultima linha antes da posicao (sem linha = desligado).
 * modo: 0 desligado, 2=55 3=50 4=45 5=40 6=35 7=30 */
typedef struct { signed char st, sub, mode; short x; } Trig;
static const Trig trig[] = {
    {0,0,5,422}, {0,0,2,3295}, {0,0,0,4330},
    {0,1,3,2487}, {0,1,0,3180}, {0,1,4,4399},
    {1,0,3,1609}, {1,0,7,2265}, {1,0,6,3630}, {1,0,2,5446}, {1,0,7,5950},
    {1,1,0,112}, {1,1,3,1219}, {1,1,0,1836}, {1,1,3,3508}, {1,1,0,4583},
    {2,0,6,151}, {2,0,4,1883}, {2,0,7,6096},
    {2,1,4,140}, {2,1,6,3031}, {2,1,6,3613}, {2,1,0,3681}, {2,1,6,4055}, {2,1,6,4598}, {2,1,0,4709},
    {2,1,6,4885}, {2,1,6,5366}, {2,1,0,5463}, {2,1,6,5666}, {2,1,6,6096}, {2,1,0,6226}, {2,1,4,6854},
    {3,1,3,160}, {3,1,0,2812},
    {4,0,4,128},
    {4,1,3,64}, {4,1,0,1921},
    {5,1,3,16983},
    {7,1,3,2274}, {7,1,0,2580},
    {8,1,3,104}, {8,1,0,5879}, {8,1,3,7764}, {8,1,0,9324},
    {11,1,3,3343},
};
#define NTRIG ((int)(sizeof trig / sizeof trig[0]))
static int trig_mode_at(int st, int sub, int x) {
    int m = 0, bx = -100000;
    for (int i = 0; i < NTRIG; i++)
        if (trig[i].st == st && trig[i].sub == sub && trig[i].x <= x && trig[i].x >= bx) { bx = trig[i].x; m = trig[i].mode; }
    return m;
}
static void zone_update(void) {
    static int pst = -999, psub = -999, ppx;
    extern int n64_frameskip;
    n64_player_where(&n64_pst, &n64_psub, &n64_px, &n64_py);
    n64_zone_active = 1;
    int d = n64_px - ppx; if (d < 0) d = -d;
    if (n64_pst != pst || n64_psub != psub || d > 256) {
        n64_frameskip = trig_mode_at(n64_pst, n64_psub, n64_px);
    } else if (n64_px != ppx) {
        int lo = ppx < n64_px ? ppx : n64_px, hi = ppx < n64_px ? n64_px : ppx;
        for (int i = 0; i < NTRIG; i++) {
            const Trig* t = &trig[i];
            if (t->st != n64_pst || t->sub != n64_psub) continue;
            /* cruzou: a linha ficou entre a posicao anterior e a atual */
            if ((ppx < t->x && n64_px >= t->x) || (ppx >= t->x && n64_px < t->x)) n64_frameskip = t->mode;
        }
        (void)lo; (void)hi;
    }
    pst = n64_pst; psub = n64_psub; ppx = n64_px;
}
/* pulo de desenho (L+R+Z + C-esquerda liga/desliga): se o quadro anterior passou do tempo,
 * este quadro so roda a logica do jogo e nao desenha (no maximo 1 pulo seguido: o desenho cai
 * para 30 por segundo nos trechos pesados, o jogo continua na velocidade certa) */
int n64_frameskip = 0;   /* pulo de desenho: desligado de inicio (L+R+Z + C-esquerda liga) */
unsigned long n64_skipped;                 /* relogio (como ate a v45); D-baixo troca */
static volatile uint32_t vi_count; static uint32_t vi_seen; static int vi_hooked;
uint32_t n64_vi_repeats;               /* retracos em que a tela mostrou a mesma imagem de novo */
static void vi_tick(void) {
    static uint32_t last_origin;
    uint32_t o = *(volatile uint32_t*)0xA4400004;   /* VI_ORIGIN: imagem que o VI esta mostrando */
    if (o == last_origin) n64_vi_repeats++;
    last_origin = o;
    vi_count++;
}

extern void n64_frame_hook(void);   /* main.c: tela de diagnostico */

bool InitPlatform(void) { return true; }
void ResetPlatform(void) {}

int Psyz_VideoVSync(int mode) {
    uint32_t cur = (uint32_t)TICKS_TO_MS(get_ticks());
    unsigned short ret = mode >= 0 ? (unsigned short)(cur - last_vsync_ms)
                                   : (unsigned short)stats.total_frames;
    if (mode == 0) {
        uint64_t now = TICKS_TO_US(get_ticks());
        if (vsync_mode != PSYZ_VSYNC_LIMITLESS) {
            /* espera o retraco vertical DE VERDADE da tela (interrupcao do VI), como o VSync
             * do PS1. Antes era um relogio de 16,683 ms solto: o jogo escorregava em relacao
             * a tela e as vezes um quadro aparecia 2 vezes e o seguinte era pulado (tremida) */
            extern void n64_vsync_wait_us(uint32_t);
            uint64_t w0 = TICKS_TO_US(get_ticks());
            {   extern int gfx_skip_draw;
                int late = n64_vsync_timer ? (next_frame_us != 0 && w0 > next_frame_us + 500)
                                           : (vi_count - vi_seen >= 2);
                /* v90: 1 = automatico (pula o quadro depois de um atrasado, como na v89);
                 * 2..5 = ritmo fixo: em cada grupo de N quadros o ultimo nao e desenhado
                 * (50 = desenha 5 pula 1, 45 = 3/1, 40 = 2/1, 30 = 1/1). A logica fica a 60. */
                /* v113: 1 = automatico; 2..7 = ritmo fixo de 55, 50, 45, 40, 35 ou 30 desenhos
                 * por segundo, com os quadros pulados espalhados por igual (acumulador). A
                 * logica do jogo continua a 60. */
                static const int rate[8] = { 60, 60, 55, 50, 45, 40, 35, 30 };
                static int fs_acc;
                zone_update();
                if (!n64_zone_active) { gfx_skip_draw = 0; goto fs_done; }
                if (n64_frameskip == 1) {
                    if (late && !gfx_skip_draw) { gfx_skip_draw = 1; n64_skipped++; }
                    else gfx_skip_draw = 0;
                } else if (n64_frameskip >= 2 && n64_frameskip <= 7) {
                    fs_acc += rate[n64_frameskip];
                    if (fs_acc >= 60) { fs_acc -= 60; gfx_skip_draw = 0; }
                    else { gfx_skip_draw = 1; n64_skipped++; }
                } else gfx_skip_draw = 0;
                fs_done:;
            }
            if (!vi_hooked) { register_VI_handler(vi_tick); vi_hooked = 1; vi_seen = vi_count; }
            if (n64_vsync_timer) {               /* modo antigo (relogio), para comparar */
                if (next_frame_us == 0 || w0 > next_frame_us + 100000) next_frame_us = w0;
                while (TICKS_TO_US(get_ticks()) < next_frame_us) {}
                next_frame_us += 16683;
            } else if (vi_count == vi_seen) {
                uint64_t lim = w0 + 20000;           /* seguranca: sem VI, cai no relogio */
                while (vi_count == vi_seen && TICKS_TO_US(get_ticks()) < lim) {}
            }
            vi_seen = vi_count;
            n64_vsync_wait_us((uint32_t)(TICKS_TO_US(get_ticks()) - w0));
            (void)now;
        }
        stats.total_frames++;
        {   /* sem saida de som ainda: o SPU/CD andam no tempo real mesmo assim (o fim das
             * musicas e dos sons libera cenas do jogo, como a saida depois do chefe) */
            static uint64_t au_last; static uint32_t au_frac;
            uint64_t tnow = TICKS_TO_US(get_ticks());
            if (au_last == 0) au_last = tnow;
            uint64_t dt = tnow - au_last; au_last = tnow;
            if (dt > 100000) dt = 100000;
            uint32_t acc = (uint32_t)dt * 441u + au_frac;   /* 44100 Hz: 44,1 amostras/ms */
            int n = (int)(acc / 10000u); au_frac = acc % 10000u;
            if (n > 0) { extern void Psyz_SpuAdvanceSilent(int); extern uint32_t n64_t_som; uint64_t s0 = TICKS_TO_US(get_ticks()); Psyz_SpuAdvanceSilent(n); n64_t_som += (uint32_t)(TICKS_TO_US(get_ticks()) - s0); }
        }
        { extern void n64_audio_frame(void); n64_audio_frame(); }   /* v92: saida de som */
        { extern void n64_watch_frame(void); n64_watch_frame(); }
        { extern void n64_gfx_vsync_check(void); n64_gfx_vsync_check(); }
        n64_frame_hook();
    }
    last_vsync_ms = cur;
    return ret;
}

int Psyz_VideoSetVsyncMode(PsyzVsyncMode mode) { if (mode < 0 || mode > 3) return -1; vsync_mode = mode; return 0; }
PsyzVsyncMode Psyz_VideoGetVsyncMode(void) { return vsync_mode; }
int Psyz_VideoSetDitheringMode(PsyzDitherMode mode) { dither_mode = mode; return 0; }
PsyzDitherMode Psyz_VideoGetDitheringMode(void) { return dither_mode; }
int Psyz_VideoSetAspectMode(PsyzAspectMode mode) { aspect_mode = mode; return 0; }
PsyzAspectMode Psyz_VideoGetAspectMode(void) { return aspect_mode; }
PsyzSize Psyz_VideoGetDisplaySize(void) { PsyzSize s = {320, 240}; return s; }
void Psyz_VideoSetDrawArea(PsyzRect rect) { (void)rect; }
int Psyz_VideoStats(PsyzVideoStats* out) { if (!out) return -1; *out = stats; return 0; }
unsigned char* Psyz_VideoAllocCapturedFrame(int* w, int* h) { *w = 0; *h = 0; return NULL; }
unsigned char* Psyz_VideoAllocVramDump(int* w, int* h) { *w = 0; *h = 0; return NULL; }

