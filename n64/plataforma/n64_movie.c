// Plataforma N64: videos do jogo (as animacoes do PS1, convertidas para MPEG-1 + audio)
// lidos do cartao SD do flashcart: sd:/mmx4/vNNN.m1v e sd:/mmx4/vNNN.wav64 (NNN = numero do
// arquivo do disco). Sem o arquivo (ou sem SD, como no emulador) o video e pulado.
#include <libdragon.h>
#include <rdpq_debug.h>
#include <stdio.h>
#include <errno.h>

volatile int n64_movie_active = 0;
int n64_sd_ok = -1;
int n64_sd_diag[6];
int n64_mv_heap;                /* resultado da montagem do SD no boot */
int n64_mv_last = -1, n64_mv_res = 0, n64_mv_errno = 0;   /* medidor: ultimo video pedido */

extern void gfx_core_external_begin(void);
extern void n64_gfx_reset_state(void);
extern void n64_audio_stop_all(void);
extern void n64_call_on_big_stack(void (*fn)(void), int size);

static char vfn[48], afn[48];
static int have_audio, inited, ahead = 2, cur_id;
/* v140: reserva dos quadros do video (entregue ao pl_mpeg quando ele pede exatamente esse tamanho) */
void* __real_malloc_uncached(size_t size);

static void* mv_pool; static size_t mv_pool_sz;

void* __wrap_malloc_uncached(size_t size) {
    if (mv_pool && size == mv_pool_sz) { void* p = mv_pool; mv_pool = NULL; return p; }
    return __real_malloc_uncached(size);
}
int n64_mv_ahead = -1;

static int skip_req;
static void osd(void* ctx, int frame_idx, float t, fmv_control_t* ctrl) {
    (void)ctx; (void)frame_idx; (void)t;
    joypad_poll();
    joypad_buttons_t b = joypad_get_buttons_pressed(JOYPAD_PORT_1);
    /* v142: pular logo no comeco do video travava o chip grafico (deixando correr um pouco
     * passava normal). START no comeco fica guardado e o video so para depois de ~2 s. */
    if (frame_idx < 2) skip_req = 0;
    if (b.start) skip_req = 1;
#ifndef TESTE_SEM_PULAR
    if (skip_req && frame_idx >= 50) ctrl->stop(ctrl);
#endif
}
/* v161: limpeza estilo PS1 (ResetGraph / VSync / ClearImage / DrawSync no movie.c original):
 * apaga TODAS as telas com preto, espera o chip terminar e espera alguns retracos da TV antes
 * de seguir. Antes e depois de cada video, assim dois videos seguidos nunca se encostam. */
#define SYNC_TUDO (RDPQ_CFG_AUTOSYNCPIPE | RDPQ_CFG_AUTOSYNCLOAD | RDPQ_CFG_AUTOSYNCTILE)
static void tela_preta(int retracos) {
    rdpq_sync_full(NULL, NULL);
    rspq_wait();
    int n = (int)display_get_num_buffers();
    for (int i = 0; i < n; i++) {
        surface_t* s = display_get();
        rdpq_attach_clear(s, NULL);     /* preto */
        rdpq_detach_show();
    }
    rspq_wait();
    for (int i = 0; i < retracos; i++) vi_wait_vblank();
    rdpq_sync_full(NULL, NULL);
    rspq_wait();
}
static void play(void) {
    /* v154: sem yuv_init proprio. Antes o jogo segurava o yuv aberto para sempre: a area
     * interna de ampliacao nunca era apagada e passava de um video para o outro. Agora o
     * fmv_play abre e fecha tudo a cada video (yuv_init/yuv_close dele mesmo). */
    if (!inited) { video_register_codec(&mpeg1_codec); inited = 1; }
    /* v155: o desenho do jogo manda comandos crus ao chip grafico e cuida das proprias
     * sincronizacoes; o player usa o rdpq, que nao sabe o que ficou pendente. Um SYNC_FULL
     * antes e depois do video deixa o RDP limpo na troca (a falta de sincronizacao na troca
     * pode travar o RDP: "RDP hardware bug", que aparecia so as vezes, perto dos videos) */
    rdpq_sync_full(NULL, NULL);
    rspq_wait();
    /* v161: o jogo deixa a sincronizacao automatica do RDP DESLIGADA (ele manda as dele a mao).
     * O player e o ampliador usam o rdpq e contam com ela ligada: sem isso, cargas de textura
     * e trocas de modo iam sem SYNC e o RDP podia travar de vez em quando. Liga so no video. */
    uint32_t cfg_antes = rdpq_config_enable(SYNC_TUDO);
    tela_preta(4);
#ifdef TESTE_VALIDADOR
    /* diagnostico: validador do chip grafico ligado so na abertura. Se o RDP travar, a tela
     * de erro diz qual comando causou e por que. Deixa o video mais lento. */
    static int dbg_on;
    int dbg = (cur_id == 139);
    if (dbg && !dbg_on) { rdpq_debug_start(); dbg_on = 1; }
#endif
    fmv_play(vfn, &(fmv_parms_t){
        .disable_display_init = true,
        .audio_fn = have_audio ? afn : NULL,
        .disable_audio = !have_audio,
        .audio_mixer_channel = 24,
        .osd_callback = osd,
        .decode_ahead_pics = ahead,       /* v129: escolhido conforme a memoria livre */
#ifdef TESTE_SEM_PULO_QUADRO
        .disable_frame_skipping = true,   /* teste: sem descartar quadros quando atrasa */
#endif
    });
    rspq_wait();
    /* v154: o ampliador deixava o "atalho" 2 do chip grafico apontando para a area dele, que
     * acabou de ser apagada. Zera o atalho antes de o jogo voltar a desenhar. */
#ifdef TESTE_VALIDADOR
    /* v159: o validador continua ligado DEPOIS da abertura (o travamento vem na volta ao jogo) */
    (void)dbg;
#endif
    rdpq_set_lookup_address(2, NULL);
    tela_preta(6);                    /* v161: tela apagada e pausa antes de voltar ao jogo */
    rdpq_config_set(cfg_antes);       /* volta ao jeito do jogo (sincronizacao manual) */
    rdpq_sync_full(NULL, NULL);
    rspq_wait();
}

/* 0 = tocou, -1 = nao tem o video */
int n64_movie_play(int file_id) {
#ifdef TESTE_SEM_VIDEO
    if (file_id == TESTE_SEM_VIDEO) return -1;      /* teste: este video nao toca */
#endif
    snprintf(vfn, sizeof vfn, "sd:/mmx4/v%03d.m1v", file_id);
    snprintf(afn, sizeof afn, "sd:/mmx4/v%03d.wav64", file_id);
    n64_mv_last = file_id; cur_id = file_id; n64_mv_res = -1; errno = 0;
    n64_movie_active = 1;   /* v129: vigia quieto desde ja */
    FILE* f = fopen(vfn, "rb");
    if (!f) {
        /* v117: sem SD (ou o cartucho nao deixa ler): o video dentro da ROM (H.264) */
        n64_mv_errno = errno;
        snprintf(vfn, sizeof vfn, "rom:/mv/v%03d.h264", file_id);
        snprintf(afn, sizeof afn, "rom:/mv/v%03d.wav64", file_id);
        f = fopen(vfn, "rb");
        if (!f) {                                  /* v121: ou em MPEG-1 */
            snprintf(vfn, sizeof vfn, "rom:/mv/v%03d.m1v", file_id);
            f = fopen(vfn, "rb");
        }
        if (!f) { n64_movie_active = 0; return -1; }
        n64_mv_res = 2;
    } else n64_mv_res = 1;
    /* v129: tamanho do video (cabecalho MPEG-1) para saber quanta memoria ele pede */
    unsigned char hd[8] = {0};
    int vw = 0, vh = 0;
    if (fread(hd, 1, 8, f) == 8 && hd[0] == 0 && hd[1] == 0 && hd[2] == 1 && hd[3] == 0xB3) {
        vw = (hd[4] << 4) | (hd[5] >> 4);
        vh = ((hd[5] & 15) << 8) | hd[6];
    }
    fclose(f);
    f = fopen(afn, "rb");
    have_audio = f != NULL;
    if (f) fclose(f);
    { extern void n64_audio_ensure(void); n64_audio_ensure(); }
    n64_audio_stop_all();
    gfx_core_external_begin();
    rspq_wait();
    { extern int gfx_heap_free_kb(void); n64_mv_heap = gfx_heap_free_kb(); }
    /* v129: o decodificador pede um bloco unico para (3 + adiantados) quadros. Depois de uma fase
     * a memoria fica picotada; testa antes se cabe e, se nao, adianta menos quadros. Se nem
     * assim couber, pula o video em vez de travar o jogo. */
    {
        int mw = ((vw + 15) >> 4) << 4, mh = ((vh + 15) >> 4) << 4;
        size_t fsz = (size_t)mw * mh * 3 / 2;
        if (!fsz) fsz = 320 * 240 * 3 / 2;
        ahead = -1;
        /* v140: o bloco dos quadros e reservado AQUI, antes de tudo, e fica guardado ate o
         * decodificador pedir (ver __wrap_malloc_uncached). Antes eu so testava e soltava: o
         * player alocava outras coisas primeiro, picotava a memoria e o bloco nao cabia mais. */
        for (int a = 2; a >= 1 && ahead < 0; a--) {   /* 0 nao vale: o fmv trocaria por 8 */
            void* fr = __real_malloc_uncached(fsz * (3 + a));
            void* st = fr ? memalign(16, 128 * 1024) : NULL;   /* a pilha temporaria do video */
            void* fol = st ? malloc(96 * 1024) : NULL;         /* folga: buffer do arquivo (32 KB), audio, yuv */
            if (fol) { ahead = a; mv_pool = fr; mv_pool_sz = fsz * (3 + a); fr = NULL; }
            if (fol) free(fol);
            if (st) free(st);
            if (fr) free_uncached(fr);
        }
        n64_mv_ahead = ahead;
        if (ahead < 0) { n64_movie_active = 0; n64_mv_res = -2; n64_gfx_reset_state(); return -1; }
    }
    n64_movie_active = 1;
    n64_call_on_big_stack(play, 128 * 1024);
    if (mv_pool) { free_uncached(mv_pool); mv_pool = NULL; }   /* nao foi usado */
    n64_movie_active = 0;
    n64_gfx_reset_state();
    return 0;
}
