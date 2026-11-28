/* n64_main.c — ponto de entrada do Mega Man X4 no N64 (descompilacao + PSY-Z).
 * Por enquanto: tela de texto com o log; o jogo roda por baixo sem imagem. */
#include <libdragon.h>
#include <cop0.h>
#include <stdio.h>
#include <string.h>
#include <psyz.h>
#include <psyz/cd.h>
#include <psyz/spu.h>

void func_80012024(void);           /* main() do jogo */

#define LOG_LINES 24
#define LOG_COLS 64
static char log_buf[LOG_LINES][LOG_COLS];
static int log_head, log_count;
static unsigned long log_total, frames;

extern int n64_gfx_started;
static void screen_draw(void) {
    if (n64_gfx_started) return;   /* o jogo ja esta desenhando */
    console_clear();
    printf("MMX4 N64 (decomp)  quadro %lu  msgs %lu\n", frames, log_total);
    for (int i = 0; i < log_count; i++) printf("%s\n", log_buf[(log_head + i) % LOG_LINES]);
    console_render();
}

void n64_log_line(const char* line) {
    int idx;
    debugf("%s\n", line);
    log_total++;
    if (log_count < LOG_LINES) idx = (log_head + log_count++) % LOG_LINES;
    else { idx = log_head; log_head = (log_head + 1) % LOG_LINES; }
    snprintf(log_buf[idx], LOG_COLS, "%.63s", line);
}

void n64_frame_hook(void) {
    frames++;
    if ((frames % 30) == 0) screen_draw();
}

static const char* const discos[] = {
    "sd:/mmx4/mmx4.cue", "sd:/mmx4.cue", "rom:/mmx4.pak", NULL
};

/* vigia: a cada 0,5 s anota onde o processador esta (EPC da interrupcao) e um pedaco da pilha;
 * se o laco principal do jogo parar por 3 s, escreve isso por cima da imagem congelada */
extern unsigned long n64_dbg_ml[8];
extern int n64_gfx_started;
surface_t* n64_surfs[3];
static uint32_t epcs[8]; static int epc_n;
unsigned long n64_vigia_ticks;
static void vigia(int ovfl) {
    static unsigned long last; static int parado, mostrado;
    (void)ovfl;
    n64_vigia_ticks++;
    epcs[epc_n++ & 7] = C0_READ_EPC();
    extern volatile int n64_movie_active;
    if (!n64_gfx_started || n64_movie_active || n64_dbg_ml[0] < 60 || n64_dbg_ml[0] != last) { last = n64_dbg_ml[0]; parado = 0; return; }
#ifdef SEM_MEDIDOR
    return;                                  /* v149: sem aviso de depuracao na versao final */
#endif
    if (++parado < 6 || mostrado) return;
    mostrado = 1;
    char l[4][96];
    snprintf(l[0], 96, "TRAVOU laco %lu a %lu b %lu c %lu", n64_dbg_ml[0], n64_dbg_ml[1], n64_dbg_ml[2], n64_dbg_ml[3]);
    snprintf(l[1], 96, "pc %08lX %08lX %08lX %08lX", (unsigned long)epcs[0], (unsigned long)epcs[1], (unsigned long)epcs[2], (unsigned long)epcs[3]);
    snprintf(l[2], 96, "pc %08lX %08lX %08lX %08lX", (unsigned long)epcs[4], (unsigned long)epcs[5], (unsigned long)epcs[6], (unsigned long)epcs[7]);
    {   extern char __text_start[], __text_end[];
        uint32_t* sp; __asm__ volatile("move %0, $29" : "=r"(sp));
        int k = snprintf(l[3], 96, "pilha"), got = 0;
        for (int i = 0; i < 1500 && got < 9; i++)
            if (sp[i] >= (uint32_t)(uintptr_t)__text_start && sp[i] < (uint32_t)(uintptr_t)__text_end) {
                k += snprintf(l[3] + k, 96 - k, " %05lX", (unsigned long)(sp[i] & 0xFFFFF)); got++;
            }
    }
    for (int s = 0; s < 3; s++) if (n64_surfs[s]) {
        surface_t* f = n64_surfs[s];
        graphics_draw_box(f, 0, 150, 320, 60, graphics_make_color(120, 0, 0, 255));
        for (int i = 0; i < 4; i++) graphics_draw_text(f, 4, 154 + i * 14, l[i]);
        data_cache_hit_writeback(f->buffer, f->stride * f->height);
    }
}

int main(void) {
    console_init();
    console_set_render_mode(RENDER_MANUAL);
    debug_init_isviewer();
    debug_init_usblog();
    dfs_init(DFS_DEFAULT_LOCATION);
    joypad_init();
    timer_init();
    n64_log_line("Mega Man X4 - N64 (descompilacao)");
    { extern int n64_sd_ok; n64_sd_ok = debug_init_sdfs("sd:/", -1) ? 1 : 0; }
    {   /* v116: diagnostico do SD: le o setor 0 do cartao direto (sem sistema de arquivos) */
        extern int cart_type; extern int cart_card_rd_dram(void*, uint32_t, uint32_t);
        extern int n64_sd_diag[6];
        static uint8_t sec0[512] __attribute__((aligned(16)));
        data_cache_hit_writeback_invalidate(sec0, 512);
        int r = cart_card_rd_dram(sec0, 0, 1);
        data_cache_hit_invalidate(sec0, 512);
        n64_sd_diag[0] = cart_type; n64_sd_diag[1] = r;
        n64_sd_diag[2] = (sec0[510] << 8) | sec0[511];   /* 55AA = setor valido */
        n64_sd_diag[3] = sec0[0x1C2];                      /* tipo da 1a particao */
        n64_sd_diag[4] = (sec0[0x52] << 8) | sec0[0x53];   /* "FA" de FAT32 se o cartao nao tem particao */
        n64_sd_diag[5] = sec0[3];                          /* 'E' de EXFAT se sem particao */
    }
    int ok = 0;
    for (int i = 0; discos[i] && !ok; i++) {
        if (Psyz_CdSetDiskPath(discos[i]) == 0) {
            char b[64]; snprintf(b, sizeof b, "disco: %s", discos[i]); n64_log_line(b); ok = 1;
        }
    }
    if (!ok) n64_log_line("DISCO NAO ENCONTRADO (coloque mmx4.cue/.bin no SD)");
    screen_draw();
    Psyz_SpuInit();
    new_timer(TIMER_TICKS(500000), TF_CONTINUOUS, vigia);
    { extern void n64_prof_init(void); n64_prof_init(); }
    { extern void n64_fix_collision_tables(void); n64_fix_collision_tables(); }
    {   /* paleta principal (D_800F1660): bytes do PS1 lidos como cores u16 */
        extern unsigned char D_800F1660[0x200];
        for (int i = 0; i < 0x200; i += 2) { unsigned char t = D_800F1660[i]; D_800F1660[i] = D_800F1660[i + 1]; D_800F1660[i + 1] = t; }
    }
    {   /* carregamento como no PS1: tela "Now Loading" desenhada enquanto carrega */
        extern int mmx4_pc_canonical_load;
        mmx4_pc_canonical_load = 1;
    }
    func_80012024();
    n64_log_line("o jogo saiu de main()");
    for (;;) screen_draw();
}
