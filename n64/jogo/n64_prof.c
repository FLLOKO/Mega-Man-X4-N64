/* Perfil no proprio N64: um timer a 2 kHz anota onde o processador esta (EPC) e soma por
 * funcao, usando a tabela de simbolos gravada no DFS (syms.bin, gerada do .elf no build).
 * L+R+Z+C-cima mostra as funcoes que mais gastam tempo na ultima janela de 1 s. */
#include <libdragon.h>
#ifndef SEM_PERFIL
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

typedef struct { uint32_t addr; uint8_t cat; char name[27]; } psym_t;
static psym_t* syms; static int nsyms;
static uint16_t* cnt;           /* amostras da janela atual */
static uint32_t total, outside;
static uint32_t catc[10], frames_win;
static uint32_t cat_show[10], total_show = 1, frames_show = 1, win_ms_show = 1000;
static int ent_show[16];
static const char* const catn[10] = { "logica jogo", "cenario(BG)", "pc (decomp)", "psyz/libgpu",
    "video1 PS1>tex", "video2 RDP", "cola N64", "ESPERA vsync", "libdragon/libc", "fora" };
static int top_i[14]; static uint16_t top_c[14]; static uint32_t top_total; static int ntop;
/* quem chama memset/memcpy (funcoes folha: o RA do quadro interrompido e o chamador) */
static inline uint32_t exc_frame(void) { extern void* interrupt_exception_frame; return (uint32_t)*(void* volatile*)&interrupt_exception_frame; }
static int leaf_a = -1, leaf_b = -1, leaf_c = -1;
static uint16_t* ccnt[2];
static int ctop_i[4], ctop_l[4]; static uint16_t ctop_c[4]; static int nctop;
static int sym_find(uint32_t pc) {
    if (!nsyms || pc < syms[0].addr) return -1;
    int lo = 0, hi = nsyms - 1;
    while (lo < hi) { int m = (lo + hi + 1) >> 1; if (syms[m].addr <= pc) lo = m; else hi = m - 1; }
    return lo;
}

static void tick(int ovfl) {
    (void)ovfl;
    uint32_t pc = C0_READ_EPC();
    total++;
    if (!nsyms || pc < syms[0].addr) { outside++; catc[9]++; return; }
    int lo = 0, hi = nsyms - 1;
    while (lo < hi) { int m = (lo + hi + 1) >> 1; if (syms[m].addr <= pc) lo = m; else hi = m - 1; }
    if (cnt[lo] != 0xFFFF) cnt[lo]++;
    catc[syms[lo].cat < 9 ? syms[lo].cat : 8]++;
    if ((lo == leaf_a || lo == leaf_b || lo == leaf_c) && ccnt[1] && exc_frame()) {
        uint32_t ra = (uint32_t)*(volatile uint64_t*)(exc_frame() + 32 + 31 * 8);
        int c = sym_find(ra);
        uint16_t* cc = ccnt[lo == leaf_b];
        if (c >= 0 && cc[c] != 0xFFFF) cc[c]++;
    }
}

void n64_prof_init(void) {
    /* v107: o perfil nao aparece mais no medidor (v89); nao carrega a tabela de simbolos,
     * que ocupava ~230 KB de memoria que faltava para os graficos */
    if (1) return;
    int fh = dfs_open("syms.bin");
    if (fh < 0) return;
    int sz = dfs_size(fh);
    syms = malloc(sz);
    if (!syms) { dfs_close(fh); return; }
    dfs_read(syms, 1, sz, fh); dfs_close(fh);
    nsyms = sz / (int)sizeof(psym_t);
    cnt = calloc(nsyms, 2);
    if (!cnt) { nsyms = 0; return; }
    for (int i = 0; i < nsyms; i++) {
        if (!strcmp(syms[i].name, "memset")) leaf_a = i;
        if (!strcmp(syms[i].name, "memcpy")) leaf_b = i;
        if (!strcmp(syms[i].name, "__wrap_memset")) leaf_c = i;
    }
    ccnt[0] = calloc(nsyms, 2); ccnt[1] = calloc(nsyms, 2);
    if (!ccnt[0] || !ccnt[1]) { free(ccnt[0]); free(ccnt[1]); ccnt[0] = ccnt[1] = NULL; }
    /* o timer so roda enquanto o medidor estiver na tela (n64_prof_enable):
     * desligado, o jogo fica exatamente como sem o medidor */
}
static timer_link_t* ptimer;
static int prof_on;
void n64_prof_enable(int on) {
    if (!nsyms || on == prof_on) return;
    prof_on = on;
    if (on) {
        disable_interrupts();
        memset(cnt, 0, (size_t)nsyms * 2); total = outside = 0;
        if (ccnt[1]) { memset(ccnt[0], 0, (size_t)nsyms * 2); memset(ccnt[1], 0, (size_t)nsyms * 2); } nctop = 0;
        for (int c = 0; c < 10; c++) catc[c] = 0;
        frames_win = 0; ntop = 0; total_show = 1; for (int c = 0; c < 10; c++) cat_show[c] = 0;
        enable_interrupts();
        if (!ptimer) ptimer = new_timer(TIMER_TICKS(500), TF_CONTINUOUS, tick);
        else restart_timer(ptimer);
    } else if (ptimer) stop_timer(ptimer);
}

/* chamado uma vez por quadro: a cada ~1 s fecha a janela e guarda o topo */
void n64_prof_frame(void) {
    static uint32_t t0;
    uint32_t now = TICKS_READ();
    if (!nsyms || !prof_on) return;
    frames_win++;
    int d = TICKS_DISTANCE(t0, now);
    if (d < (int)TICKS_PER_SECOND) return;
    t0 = now;
    { extern void n64_ent_count(int out[16]); n64_ent_count(ent_show); }
    disable_interrupts();
    ntop = 0;
    for (int k = 0; k < 14; k++) {
        int best = -1; uint16_t bc = 0;
        for (int i = 0; i < nsyms; i++) {
            if (cnt[i] <= bc) continue;
            int used = 0; for (int j = 0; j < ntop; j++) if (top_i[j] == i) { used = 1; break; }
            if (!used) { bc = cnt[i]; best = i; }
        }
        if (best < 0) break;
        top_i[ntop] = best; top_c[ntop] = bc; ntop++;
    }
    nctop = 0;
    if (ccnt[1]) {
        for (int k = 0; k < 4; k++) {
            int best = -1, bl = 0; uint16_t bc = 0;
            for (int l = 0; l < 2; l++)
                for (int i = 0; i < nsyms; i++) {
                    if (ccnt[l][i] <= bc) continue;
                    int used = 0; for (int j = 0; j < nctop; j++) if (ctop_i[j] == i && ctop_l[j] == l) { used = 1; break; }
                    if (!used) { bc = ccnt[l][i]; best = i; bl = l; }
                }
            if (best < 0) break;
            ctop_i[nctop] = best; ctop_l[nctop] = bl; ctop_c[nctop] = bc; nctop++;
        }
        memset(ccnt[0], 0, (size_t)nsyms * 2); memset(ccnt[1], 0, (size_t)nsyms * 2);
    }
    top_total = total ? total : 1;
    total_show = top_total; frames_show = frames_win ? frames_win : 1; frames_win = 0;
    win_ms_show = (uint32_t)TICKS_TO_MS(d); if (win_ms_show > 5000) win_ms_show = 1000;
    for (int c = 0; c < 10; c++) { cat_show[c] = catc[c]; catc[c] = 0; }
    memset(cnt, 0, (size_t)nsyms * 2); total = outside = 0;
    enable_interrupts();
}

/* pagina 0: categorias (ms por quadro) + objetos; pagina 1: funcoes mais caras */
static const char catl[10] = { 'J', 'B', 'P', 'Z', '1', '2', 'N', 'E', 'L', '?' };
int n64_prof_lines(char out[][48], int max, int page) {
    int n = 0;
    if (!nsyms) { snprintf(out[n++], 48, "perfil: sem syms.bin"); return n; }
    if (!ntop) { snprintf(out[n++], 48, "medindo... (segure 1-2 s)"); return n; }
    if (page == 0) {
        for (int c = 0; c < 10 && n < max; c++) {
            if (!cat_show[c]) continue;
            /* tempo por quadro = fracao das amostras * duracao da janela / quadros */
            unsigned us = (unsigned)((uint64_t)cat_show[c] * win_ms_show * 1000u / total_show / frames_show);
            unsigned pm = cat_show[c] * 1000u / total_show;
            snprintf(out[n++], 48, "%c %-15s %2u.%ums %2u%%", catl[c], catn[c], us / 1000, (us / 100) % 10, pm / 10);
        }
        if (n < max) snprintf(out[n++], 48, "obj ativ/tela: princ %d/%d misc %d/%d", ent_show[0], ent_show[1], ent_show[2], ent_show[3]);
        if (n < max) snprintf(out[n++], 48, " efe %d/%d item %d/%d tiro %d/%d", ent_show[4], ent_show[5], ent_show[6], ent_show[7], ent_show[8], ent_show[9]);
        if (n < max) snprintf(out[n++], 48, " vis %d/%d arma %d/%d unk %d/%d", ent_show[10], ent_show[11], ent_show[12], ent_show[13], ent_show[14], ent_show[15]);
        return n;
    }
    for (int k = 0; k < ntop && n < max - nctop; k++) {
        unsigned us = (unsigned)((uint64_t)top_c[k] * win_ms_show * 1000u / top_total / frames_show);
        snprintf(out[n++], 48, "%c %2u.%ums %.26s", catl[syms[top_i[k]].cat < 10 ? syms[top_i[k]].cat : 9], us / 1000, (us / 100) % 10, syms[top_i[k]].name);
    }
    for (int k = 0; k < nctop && n < max; k++) {
        unsigned us = (unsigned)((uint64_t)ctop_c[k] * win_ms_show * 1000u / top_total / frames_show);
        snprintf(out[n++], 48, "%s %2u.%ums <%.24s", ctop_l[k] ? "cpy" : "set", us / 1000, (us / 100) % 10, syms[ctop_i[k]].name);
    }
    return n;
}
#else   /* build sem medidor: nada roda */
void n64_prof_init(void) {}
void n64_prof_enable(int on) { (void)on; }
void n64_prof_frame(void) {}
int n64_prof_lines(char out[][48], int max, int page) { (void)out; (void)max; (void)page; return 0; }
#endif
