/* Conversao de endianness dos dados do disco (PS1 = little-endian, N64 = big-endian).
 *
 * O jogo carrega do CD blocos de varios "tipos" (kind, 0..21) e alguns arquivos
 * inteiros (RAW). Cada formato foi mapeado observando, no banco de testes, a largura
 * de cada leitura que o codigo do jogo faz em cada deslocamento (u8/u16/u32), e os
 * conversores abaixo foram validados contra esses mapas (0 divergencias). A ideia e a
 * mesma do port de GameCube da Capcom (src/gc/gcLoad.c): converter ao carregar.
 *
 * Compilado com N64_ENDIAN_TEST, em vez de inverter bytes ele registra o tipo de cada
 * byte (para o teste automatico no PC). */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef N64_ENDIAN_TEST
extern void endian_test_mark(uint8_t* p, int width);
#define SW16(p) endian_test_mark((uint8_t*)(p), 2)
#define SW32(p) endian_test_mark((uint8_t*)(p), 4)
static uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t* p) { return (uint32_t)(p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24)); }
#else
static inline void SW16(void* v) { uint8_t* p = v; uint8_t t = p[0]; p[0] = p[1]; p[1] = t; }
static inline void SW32(void* v) { uint8_t* p = v; uint8_t t = p[0]; p[0] = p[3]; p[3] = t; t = p[1]; p[1] = p[2]; p[2] = t; }
/* leitura de valores ainda no formato do PS1 (antes de converter) */
static uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t* p) { return (uint32_t)(p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24)); }
#endif

static void swap16_all(uint8_t* d, uint32_t n) { for (uint32_t i = 0; i + 2 <= n; i += 2) SW16(d + i); }
static void swap32_all(uint8_t* d, uint32_t n) { for (uint32_t i = 0; i + 4 <= n; i += 4) SW32(d + i); }

/* tabelas de "padroes" (sprites, menus, titulo, janelas): convPatData do port de GC.
 * Le sempre de uma copia intacta (src) e grava em d: secoes repetidas ou sobrepostas
 * nao sao convertidas duas vezes. */
static void conv_pattern(uint8_t* d, const uint8_t* src, uint32_t n, uint32_t s, uint8_t* done) {
    uint32_t count, end, j;
    if (s + 4 > n) return;
    count = rd16(src + s + 2);
    end = count;
    for (j = 0; j < end && s + 4 <= n; j++, s += 4) {
        if (j < count) {
            end += rd16(src + s);
            if (!done[s >> 2]) { done[s >> 2] = 1; SW16(d + s); SW16(d + s + 2); }
        }
    }
}
static void conv_patdata(uint8_t* d, uint32_t n) {
    uint32_t offs[64], k = 0, s = 0;
    uint8_t* src = malloc(n);
    uint8_t* done = calloc(n / 4 + 1, 1);
    if (!src || !done) { free(src); free(done); return; }
    memcpy(src, d, n);
    while (s + 4 <= n && rd16(src + s + 2) == 0 && k < 64) {
        offs[k++] = rd32(src + s);
        done[s >> 2] = 1;
        SW32(d + s);
        s += 4;
    }
    if (k == 0) conv_pattern(d, src, n, 0, done);
    else for (uint32_t i = 0; i < k; i++) conv_pattern(d, src, n, offs[i], done);
    free(src); free(done);
}

/* graficos do jogador (kind 2): tabela de secoes; cada secao = tabela de entradas u32
 * (deslocamento em 20 bits + campos) seguida de dados u16 */
static int cmp_u32(const void* a, const void* b) { uint32_t x = *(const uint32_t*)a, y = *(const uint32_t*)b; return x < y ? -1 : x > y; }
#include <stdlib.h>
static void conv_kind02(uint8_t* d, uint32_t n) {
    uint32_t cnt = rd32(d) / 4, secs[64], ns = 0;
    if (cnt > 64) cnt = 64;
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t t = rd32(d + i * 4), dup = 0;
        for (uint32_t k = 0; k < ns; k++) if (secs[k] == t) dup = 1;
        if (!dup && t < n) secs[ns++] = t;
    }
    for (uint32_t i = 0; i < cnt; i++) SW32(d + i * 4);
    qsort(secs, ns, 4, cmp_u32);
    for (uint32_t i = 0; i < ns; i++) {
        uint32_t s = secs[i], end = i + 1 < ns ? secs[i + 1] : n, limit = end - s, j;
        for (j = 0; 4 * j < limit && s + 4 * j + 4 <= end; j++) {
            uint32_t off = rd32(d + s + 4 * j) & 0xFFFFF;
            if (off && off < limit) limit = off;
            SW32(d + s + 4 * j);
        }
        swap16_all(d + s + limit, end - (s + limit));
    }
}

/* arquivo de som (kinds 4, 6, 7, 8): cabecalho + comandos (bytes) + cabecalho VAB */
static void conv_sound(uint8_t* d, uint32_t n) {
    uint32_t vab, ps, p;
    if (n < 8) return;
    vab = rd32(d) & 0xFFFFFF;
    SW32(d); SW32(d + 4);
    if (vab + 0x20 > n || rd32(d + vab) != 0x56414270u) return;   /* 'VABp' */
    ps = rd16(d + vab + 0x12);
    SW32(d + vab); SW32(d + vab + 4); SW32(d + vab + 8); SW32(d + vab + 12);
    SW16(d + vab + 0x10); SW16(d + vab + 0x12); SW16(d + vab + 0x14); SW16(d + vab + 0x16);
    SW32(d + vab + 0x1C);
    p = vab + 0x20;
    for (uint32_t i = 0; i < 128 && p + 16 <= n; i++, p += 16) {      /* ProgAtr */
        SW16(d + p + 6); SW32(d + p + 8); SW32(d + p + 12);
    }
    for (uint32_t i = 0; i < ps * 16 && p + 32 <= n; i++, p += 32)    /* VagAtr */
        for (uint32_t k = 16; k < 32; k += 2) SW16(d + p + k);
    if (p + 512 <= n) swap16_all(d + p, 512);                          /* tamanhos das VAGs */
}

void mmx4_arc_convert(uint32_t kind, uint8_t* d, uint32_t n) {
    switch (kind) {
    case 0x00: case 0x05: case 0x09: case 0x10: case 0x11: case 0x14: case 0x15:
    case 0x0D:      /* paletas (cores u16), copiadas de 4 em 4 bytes pelo jogo: conversao u16 */
        swap16_all(d, n); break;
    case 0x01: case 0x0C:
        swap32_all(d, n); break;
    case 0x03: case 0x0A: case 0x12:
        conv_patdata(d, n); break;
    case 0x02:
        conv_kind02(d, n); break;
    case 0x04: case 0x06: case 0x07: case 0x08:
        conv_sound(d, n); break;
    default:            /* 0x0B, 0x0E, 0x0F, 0x13: o jogo nao le ou le so bytes */
        break;
    }
}

/* arquivos carregados inteiros */
void mmx4_raw_convert(uint32_t id, uint8_t* d, uint32_t n) {
    if (id == 0x41 || id == 0x42) {     /* janelas/menus: 4 secoes */
        uint32_t o[5];
        for (int i = 0; i < 4; i++) o[i] = rd32(d + i * 4);
        o[4] = n;
        swap32_all(d, 16);
        for (int i = 0; i < 4; i++) {
            if (o[i] >= n || o[i + 1] > n || o[i + 1] < o[i]) continue;
            if (i == 1) swap16_all(d + o[i], o[i + 1] - o[i]);           /* imagem */
            else conv_patdata(d + o[i], o[i + 1] - o[i]);
        }
    }
    /* 0x50-0x53: demonstracoes da tela de titulo (PLDEMO0x). Gravacao dos botoes u16 e
     * estado inicial do jogo; o PS1 grava em little-endian (a versao GameCube tambem converte) */
    if (id >= 0x50 && id <= 0x53 && n >= 0xD4 + 0xE10 * 2) {
        SW32(d + 0); SW32(d + 4); SW16(d + 8); SW16(d + 10);
        for (int e = 0; e < 2; e++) {               /* SerializedEngineObj (0x64 bytes) */
            uint8_t* g = d + 0x0C + e * 0x64;
            SW16(g + 4); SW16(g + 8); SW16(g + 0xA);
            SW32(g + 0x20); SW32(g + 0x2C); SW32(g + 0x38); SW32(g + 0x3C);
            SW16(g + 0x5A);
        }
        swap16_all(d + 0xD4, 0xE10 * 2);            /* botoes, um u16 por quadro */
    }
    /* 0x4A (X) / 0x4C (Zero): sequencias de musica. As SEQ ("pQES") ja sao big-endian, mas o
     * comeco do arquivo e uma tabela de posicoes u32 little-endian (8, 0x474...) */
    if (id == 0x4A || id == 0x4C) {
        uint32_t h = (uint32_t)d[0] | ((uint32_t)d[1] << 8) | ((uint32_t)d[2] << 16) | ((uint32_t)d[3] << 24);
        if (h >= 4 && h <= 64 && (h & 3) == 0 && h + 4 <= n && d[h] == 'p' && d[h + 1] == 'Q' && d[h + 2] == 'E' && d[h + 3] == 'S')
            swap32_all(d, h);
    }
}

#ifndef N64_ENDIAN_TEST
/* ganchos chamados por src/main/3D88.c (MMX4_ARC_HOOKS) */
/* diagnostico: ultimo carregamento (aparece na tela se o jogo parar de desenhar) */
uint32_t dbg_last_kind = 0xFFFF, dbg_last_size, dbg_loads;
uint32_t mmx4_arc_word(uint32_t w) { return __builtin_bswap32(w); }
void mmx4_arc_header(uint32_t word, int32_t size) { (void)word; (void)size; }
void mmx4_arc_entry(uint32_t word, uint8_t* data, int32_t size) { dbg_last_kind = word; dbg_last_size = (uint32_t)size; dbg_loads++; if (size > 0) mmx4_arc_convert(word & 0xFF, data, (uint32_t)size); }
void mmx4_raw_loaded(uint32_t id, uint8_t* data, int32_t size) { dbg_last_kind = 0x10000 | id; dbg_last_size = (uint32_t)size; dbg_loads++; if (size > 0) mmx4_raw_convert(id, data, (uint32_t)size); }
void mmx4_image_sector(uint8_t* data, int32_t size) { swap16_all(data, (uint32_t)size); }
#endif
