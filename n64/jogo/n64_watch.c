/* diagnostico: ponto de observacao do processador (WatchLo) em g_FilterAmountR.
 * Cada escrita gera uma excecao; anotamos quem escreveu (PC), desligamos o ponto e
 * deixamos a escrita acontecer. O ponto e religado uma vez por quadro. */
#include <libdragon.h>
#include <stdio.h>
extern unsigned short g_FilterAmountR;
static exception_handler_t prev_handler;
static uint32_t w_pc[8], w_cnt[8]; static int w_n;
static int armed;
static void watch_handler(exception_t* ex) {
    if (ex->code == EXCEPTION_CODE_WATCH) {
        uint32_t pc = (uint32_t)ex->regs->epc;
        int i;
        for (i = 0; i < w_n; i++) if (w_pc[i] == pc) { w_cnt[i]++; break; }
        if (i == w_n && w_n < 8) { w_pc[w_n] = pc; w_cnt[w_n] = 1; w_n++; }
        C0_WRITE_WATCHLO(0); armed = 0;
        return;
    }
    if (prev_handler) prev_handler(ex);
}
void n64_watch_frame(void) {
    static int init;
    if (!init) { init = 1; prev_handler = register_exception_handler(watch_handler); }
    if (!armed) {
        uint32_t pa = (uint32_t)PhysicalAddr(&g_FilterAmountR) & 0x1FFFFFF8u;
        C0_WRITE_WATCHLO(pa | 1);      /* bit 0 = parar em escrita */
        armed = 1;
    }
}
/* rastreio por software (build de diagnostico com -finstrument-functions no jogo):
 * ao sair de cada funcao, se g_FilterAmountR mudou, anota a funcao que esta saindo */
static uint32_t f_fn[8], f_cnt[8], f_val[8]; static int f_n; static unsigned short f_last;
__attribute__((no_instrument_function)) void __cyg_profile_func_enter(void* fn, void* site) { (void)fn; (void)site; }
__attribute__((no_instrument_function)) void __cyg_profile_func_exit(void* fn, void* site) {
    (void)site;
    unsigned short v = g_FilterAmountR;
    if (v == f_last) return;
    uint32_t a = (uint32_t)fn; int i;
    for (i = 0; i < f_n; i++) if (f_fn[i] == a) { f_cnt[i]++; f_val[i] = v; break; }
    if (i == f_n && f_n < 8) { f_fn[f_n] = a; f_cnt[f_n] = 1; f_val[f_n] = v; f_n++; }
    f_last = v;
}
int n64_watch_text(char* out, int n) {
    int k = snprintf(out, n, "F");
    for (int i = 0; i < f_n && k < n; i++) k += snprintf(out + k, n - k, " %06lX:%lu=%lu", (unsigned long)(f_fn[i] & 0xFFFFFF), (unsigned long)f_cnt[i], (unsigned long)f_val[i]);
    if (k < n) k += snprintf(out + k, n - k, "\nW");
    for (int i = 0; i < w_n && k < n; i++) k += snprintf(out + k, n - k, " %06lX:%lu", (unsigned long)(w_pc[i] & 0xFFFFFF), (unsigned long)w_cnt[i]);
    return k;
}
