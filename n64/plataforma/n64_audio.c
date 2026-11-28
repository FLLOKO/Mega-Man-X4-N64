// Plataforma N64 do PSY-Z: audio
//
// O estado do som continua sendo o do PSY-Z (Psyz_SpuAdvanceSilent anda as vozes e o CD/XA
// no tempo certo, e o jogo le esse estado). Aqui a saida so ESPELHA esse estado no mixer da
// libdragon, que mistura no RSP:
//  - efeitos: cada voz do SPU (24) vira um canal do mixer. A cada key-on o canal recomeca e
//    decodifica o ADPCM direto da RAM do SPU; altura e volume (envelope x volume da voz x
//    volume geral) sao copiados a cada quadro.
//  - musica: as faixas XA do disco foram convertidas (opus, wav64) por canal; o canal de
//    musica toca a faixa e a posicao que o CD do PSY-Z esta "lendo".
#include <libdragon.h>
#include <psyz.h>
#include <psyz/spu.h>
#include <string.h>
#include <math.h>
#undef read     /* psyz/system.h renomeia read(); aqui e o campo do waveform */

static int is_paused;
int Psyz_AudioInit(void) { return 0; }
void Psyz_AudioDestroy(void) {}
void Psyz_AudioLock(void) {}
void Psyz_AudioUnlock(void) {}
void Psyz_AudioPause(void) { is_paused = 1; }
void Psyz_AudioUnpause(void) { is_paused = 0; }
int Psyz_AudioIsPaused(void) { return is_paused; }

#define OUT_HZ   22050      /* v98: saida a 22 kHz (menos trabalho de mistura no RSP) */
#define NV       24
#define CH_MUS   24          /* musica estereo: canais 24 e 25 */
#define NCH      26

int n64_audio_on = 1;        /* L+R+Z + C-baixo liga/desliga o som (para medir) */
uint32_t n64_t_audio;        /* tempo gasto aqui no ultimo quadro (us) */

/* ---------------- efeitos (vozes do SPU) ---------------- */
typedef struct { unsigned gen, addr, loop; int on, env, pitch, vl, vr, rev; } PsyzSpuVoiceSnap;
extern int Psyz_SpuSnapshot(PsyzSpuVoiceSnap* out, int* main_l, int* main_r, int* cd_l, int* cd_r, int* flags);
extern u8* Psyz_SpuGetRam(void);

typedef struct { unsigned addr, loop, start_addr, start_loop; short h1, h2; int ended, dec; } VoiceDec;
static VoiceDec vdec[NV];
static waveform_t vwave[NV][2];       /* dois por voz, alternados a cada key-on (o mixer
                                       * reaproveita amostras se o ponteiro for o mesmo) */
static int vsel[NV], vplaying[NV];
static unsigned vgen[NV];

static void adpcm_block(const u8* b, short* h1, short* h2, int16_t* out) {
    static const int pos[5] = {0, 60, 115, 98, 122}, neg[5] = {0, 0, -52, -55, -60};
    int si = b[0] & 0x0F, sh = si > 12 ? 9 : 12 - si, fl = (b[0] >> 4) & 7;
    if (fl > 4) fl = 4;
    int f0 = pos[fl], f1 = neg[fl], p = *h1, p2 = *h2;
    for (int i = 0; i < 14; i++) {
        int byte = b[2 + i];
        for (int n = 0; n < 2; n++) {
            int t = (byte >> (n * 4)) & 0xF; if (t & 8) t -= 16;
            int s = t * (1 << sh) + ((p * f0) >> 6) + ((p2 * f1) >> 6);
            if (s > 32767) s = 32767; else if (s < -32768) s = -32768;
            out[i * 2 + n] = (int16_t)s; p2 = p; p = s;
        }
    }
    *h1 = (short)p; *h2 = (short)p2;
}

static void voice_read(void* ctx, samplebuffer_t* sbuf, int wpos, int wlen, bool seeking) {
    VoiceDec* d = (VoiceDec*)ctx;
    const u8* ram = Psyz_SpuGetRam();
    if (seeking && wpos == 0) { d->addr = d->start_addr; d->loop = d->start_loop; d->h1 = d->h2 = 0; d->ended = 0; }
    /* sempre entrega o que o mixer pediu (o mixer desta libdragon nao aceita leitura curta):
     * depois do fim da amostra vem silencio, e o canal e parado no quadro seguinte, quando o
     * PSY-Z marca a voz como terminada */
    int nb = (wlen + 27) / 28;
    int dec = d->dec < 1 ? 1 : d->dec;
    for (int k = 0; k < nb; k++) {                   /* um bloco (28 amostras) por append */
        int16_t* out = samplebuffer_append(sbuf, 28);
        /* v139: sons acima de 44,1 kHz (notas agudas: a vinheta do coracao toca a ~110 kHz)
         * passavam do limite do mixer e ficavam todos na mesma altura. Agora le "dec" blocos
         * e fica com 1 amostra a cada "dec": a voz toca a f/dec no mixer, na altura certa. */
        for (int j = 0; j < dec; j++) {
            int16_t tmp[28];
            int16_t* dst = dec == 1 ? out : tmp;
            if (d->ended) { memset(dst, 0, 56); }
            else {
                const u8* b = ram + (d->addr & (PSYZ_SPU_RAM_SIZE - 1));
                int flags = b[1];
                if (flags & 0x04) d->loop = d->addr;
                adpcm_block(b, &d->h1, &d->h2, dst);
                d->addr = (d->addr + 16) & (PSYZ_SPU_RAM_SIZE - 1);
                if (flags & 0x01) {
                    if (flags & 0x02) d->addr = d->loop;
                    else d->ended = 1;               /* fim sem repeticao: daqui em diante silencio */
                }
            }
            if (dec > 1)
                for (int i = 0; i < 28; i++) { int g = j * 28 + i; if (g % dec == 0) out[g / dec] = tmp[i]; }
        }
    }
}

/* ---------------- musica (XA convertido) ---------------- */
extern int Psyz_CdXaState(int* sector, int* file, int* channel, int* muted);
extern void Psyz_CdGetMix(int* ll, int* rl, int* lr, int* rr, int* passthrough);

typedef struct { uint16_t file, chan; uint32_t abs, nsec; uint16_t nruns; const uint8_t* runs; } XaEnt;
static XaEnt* xa_ent; static int xa_n;
static wav64_t mus_wav; static int mus_open = -1, mus_playing;

static uint32_t be32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static uint32_t be16(const uint8_t* p) { return ((uint32_t)p[0] << 8) | p[1]; }

/* tabela: para cada arquivo XA e canal, os trechos de setores do canal (1 a cada 8) */
static void xa_load_map(void) {
    FILE* f = fopen("rom:/xamap.bin", "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t* b = malloc(sz); fread(b, 1, sz, f); fclose(f);
    if (memcmp(b, "XAM2", 4)) { free(b); return; }
    xa_n = (int)be32(b + 4);
    xa_ent = calloc(xa_n, sizeof(XaEnt));
    uint8_t* p = b + 8;
    for (int i = 0; i < xa_n; i++) {
        XaEnt* e = &xa_ent[i];
        e->file = be16(p); e->chan = be16(p + 2); e->abs = be32(p + 4); e->nsec = be32(p + 8);
        e->nruns = be16(p + 12); e->runs = p + 14;
        p += 14 + 6 * e->nruns;
    }
}

/* setor (absoluto) + canal -> faixa e numero do setor dentro do canal */
static int xa_find(int sector, int chan, int* idx) {
    for (int i = 0; i < xa_n; i++) {
        XaEnt* e = &xa_ent[i];
        if (e->chan != chan || sector < (int)e->abs || sector >= (int)(e->abs + e->nsec)) continue;
        int rel = sector - (int)e->abs, n = 0;
        for (int r = 0; r < e->nruns; r++) {
            int st = (int)be32(e->runs + 6 * r), cnt = (int)be16(e->runs + 6 * r + 4);
            if (rel < st) { *idx = n; return i; }
            int k = (rel - st + 7) / 8;
            if (k < cnt) { *idx = n + k; return i; }
            n += cnt;
        }
        return -1;
    }
    return -1;
}

static void mus_stop(void) {
    if (mus_playing) { mixer_ch_stop(CH_MUS); mus_playing = 0; }
}

int n64_mus_dbg[8];   /* medidor: on, setor, canal, faixa, idx, tocando, vol x100, mudo */
extern int n64_music_state(int* sector, int* chan, int* elapsed, int* end, int* loop, unsigned* gen);
/* v100: a musica toca no relogio do audio (tempo real). So pula de posicao quando a faixa
 * comeca (ou troca) e no fim dela: repete do comeco (musica de repetir) ou para. Antes ela
 * era corrigida pelo tempo do jogo, que atrasa quando o jogo fica lento: a cada correcao
 * a musica voltava um pedaco e ficava "travando" no mesmo ponto. */
static unsigned mus_gen = ~0u;
int n64_mus_seeks, n64_mus_late;   /* medidor: pulos de posicao; quadros em que o som ficou >150 ms sem ser alimentado */
static double mus_t0, mus_t1;                        /* inicio e fim da faixa (segundos) */
static void music_frame(float gl, float gr) {
    int sector, chan, elapsed, end, loop; unsigned gen;
    int on = n64_music_state(&sector, &chan, &elapsed, &end, &loop, &gen);
    int idx = 0, idx_end = 0, e = on ? xa_find(sector, chan, &idx) : -1;
    n64_mus_dbg[0] = on; n64_mus_dbg[1] = sector; n64_mus_dbg[2] = chan; n64_mus_dbg[3] = e; n64_mus_dbg[4] = elapsed;
    n64_mus_dbg[6] = (int)(gl * 100); n64_mus_dbg[7] = loop;
    if (e < 0) { mus_stop(); mus_gen = ~0u; return; }
    if (e != mus_open) {
        mus_stop();
        if (mus_open >= 0) wav64_close(&mus_wav);
        char fn[64]; sprintf(fn, "rom:/xa/m%d_%d.wav64", xa_ent[e].file, xa_ent[e].chan);
        wav64_open(&mus_wav, fn);
        mus_open = e; mus_gen = ~0u;
    }
    if (gen != mus_gen || !mus_playing) {            /* faixa nova: comeca no ponto certo */
        mus_t0 = (double)idx * 2016.0 / 37800.0;
        if (xa_find(end, chan, &idx_end) != e || idx_end <= idx) idx_end = idx + 1000000;
        mus_t1 = (double)idx_end * 2016.0 / 37800.0;
        double want = mus_t0 + (gen == mus_gen ? (double)elapsed / 59.94 : 0.0);
        if (!mus_playing) { wav64_play(&mus_wav, CH_MUS); mus_playing = 1; }
        wav64_seek(&mus_wav, CH_MUS, want); n64_mus_seeks++;
        mus_gen = gen;
    } else {
        double cur = mixer_ch_get_pos(CH_MUS) / (double)mus_wav.wave.frequency;
        if (cur >= mus_t1) {                         /* fim da faixa */
            if (loop) { wav64_seek(&mus_wav, CH_MUS, mus_t0); n64_mus_seeks++; }
            else { mus_stop(); return; }
        }
    }
    if (!mixer_ch_playing(CH_MUS)) { mus_playing = 0; return; }
    mixer_ch_set_vol(CH_MUS, gl, gr);
    n64_mus_dbg[5] = (int)(mixer_ch_get_pos(CH_MUS) / mus_wav.wave.frequency);
}

/* ---------------- quadro ---------------- */
static int audio_ready;

static void audio_setup(void) {
    audio_init(OUT_HZ, AUDIO_INIT_LATENCY_MS(200));
    mixer_init(NCH);
    wav64_init_compression(2);                  /* v98: musica em ULC (mais leve que opus) */
    mixer_set_vol(0.5f);                        /* v98: volume geral pela metade (estava alto) */
    for (int v = 0; v < NV; v++) {
        mixer_ch_set_limits(v, 16, 44100, 0);       /* v97: limite menor = menos memoria (sons acima disso tocam a 48 kHz) */
        for (int k = 0; k < 2; k++) {
            waveform_t* w = &vwave[v][k];
            memset(w, 0, sizeof *w);
            w->name = "spu"; w->bits = 16; w->channels = 1; w->frequency = 44100;
            w->len = WAVEFORM_UNKNOWN_LEN; w->append_units = 28; w->read = voice_read; w->ctx = &vdec[v];
        }
    }
    xa_load_map();
    audio_ready = 1;
}

static inline float clampf(float x) { return x > 1.f ? 1.f : x < -1.f ? -1.f : x; }

static void audio_work(void) {
    uint32_t t0 = TICKS_TO_US(get_ticks());
    { static uint32_t last; if (last && t0 - last > 150000) n64_mus_late++; last = t0; }
    if (!audio_ready) audio_setup();
    static PsyzSpuVoiceSnap sn[NV];
    int ml, mr, cl, cr, flags;
    if (!n64_audio_on || !Psyz_SpuSnapshot(sn, &ml, &mr, &cl, &cr, &flags)) {
        for (int v = 0; v < NV; v++) if (vplaying[v]) { mixer_ch_stop(v); vplaying[v] = 0; }
        mus_stop();
        mixer_try_play();
        n64_t_audio = TICKS_TO_US(get_ticks()) - t0;
        return;
    }
    float mvl = ml / 16384.f, mvr = mr / 16384.f;
    int spu_on = flags & 1;
    for (int v = 0; v < NV; v++) {
        PsyzSpuVoiceSnap* s = &sn[v];
        if (s->on && s->gen != vgen[v]) {            /* key-on: recomeca do comeco da amostra */
            vgen[v] = s->gen;
            VoiceDec* d = &vdec[v];
            d->start_addr = s->addr; d->start_loop = s->loop;
            {   float fk = 44100.f * (float)s->pitch / 4096.f;
                int k = (int)((fk + 44099.f) / 44100.f); if (k < 1) k = 1; if (k > 4) k = 4;
                d->dec = k; }
            vsel[v] ^= 1;
            mixer_ch_play(v, &vwave[v][vsel[v]]);
            vplaying[v] = 1;
        } else if (!s->on && vplaying[v]) {
            mixer_ch_stop(v); vplaying[v] = 0;
        }
        if (vplaying[v]) {
            if (!mixer_ch_playing(v)) { vplaying[v] = 0; continue; }
            float f = 44100.f * (float)s->pitch / 4096.f / (float)(vdec[v].dec < 1 ? 1 : vdec[v].dec);
            if (f < 100.f) f = 100.f; else if (f > 44100.f) f = 44100.f;
            mixer_ch_set_freq(v, f);
            float g = spu_on ? (float)s->env / 32767.f : 0.f;
            mixer_ch_set_vol(v, clampf(g * s->vl / 32768.f * mvl), clampf(g * s->vr / 32768.f * mvr));
        }
    }
    {   /* musica: volume do CD no SPU x matriz do CdMix x volume geral */
        int ll, rl, lr, rr, pt; Psyz_CdGetMix(&ll, &rl, &lr, &rr, &pt);
        float ml2 = pt ? 1.f : ll / 128.f, mr2 = pt ? 1.f : rr / 128.f;
        /* (o bit "CD ligado" do SPUCNT fica desligado neste jogo depois do inicio; o PS1
         * toca a musica assim mesmo, entao aqui so valem os volumes) */
        float gl = clampf(cl / 32768.f * ml2 * mvl);
        float gr = clampf(cr / 32768.f * mr2 * mvr);
        n64_mus_dbg[5] = -1;
        if (xa_n) music_frame(gl, gr); else n64_mus_dbg[0] = -9;
    }
    mixer_try_play();
    n64_t_audio = TICKS_TO_US(get_ticks()) - t0;
}

/* chamado a cada quadro (VSync): o trabalho roda numa pilha propria (n64_threads.c) */
void n64_audio_frame(void) {
    extern void n64_call_on_audio_stack(void (*fn)(void));
    n64_call_on_audio_stack(audio_work);
}

/* v114: antes de um video: para todos os canais (efeitos e musica) */
void n64_audio_stop_all(void) {
    if (!audio_ready) return;
    for (int v = 0; v < NV; v++) if (vplaying[v]) { mixer_ch_stop(v); vplaying[v] = 0; }
    mus_stop(); mus_gen = ~0u;
    if (mus_open >= 0) { wav64_close(&mus_wav); mus_open = -1; }   /* v121: solta a musica (memoria) */
}
/* v118: o video pode vir antes do primeiro quadro do jogo (logo da Capcom): liga o som antes */
void n64_audio_ensure(void) { if (!audio_ready) audio_setup(); }
