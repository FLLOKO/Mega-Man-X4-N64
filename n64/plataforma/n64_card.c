// Plataforma N64: o Memory Card do PS1 vira um arquivo no Controller Pak (Memory Pak)
// encaixado no controle 1. O jogo continua vendo um "Memory Card" (src/pc/memcard.c, ramo
// MMX4_N64): o save do jogo (1 bloco de 8 KB do cartao) fica numa nota de 32 paginas do Pak.
#include <libdragon.h>
#include <errno.h>
#include <string.h>
#include <stdio.h>

#define SAVE_PATH "cpak1:/MMX4.CP-MEGAMAN X4.A"
#define SAVE_SIZE 0x2000

static int mounted;
static uint32_t last_check_ms;
static int last_state = -1;            /* -1 sem pak, -2 pak sem formato, 0 pronto */

static uint32_t now_ms(void) { return (uint32_t)TICKS_TO_MS(get_ticks()); }

/* monta o Pak (re-confere no maximo 2x por segundo: o jogo consulta o cartao varias vezes) */
static int card_state(int force) {
    uint32_t t = now_ms();
    if (!force && last_state != -9 && t - last_check_ms < 500) return last_state;
    last_check_ms = t;
    if (joypad_get_accessory_type(JOYPAD_PORT_1) != JOYPAD_ACCESSORY_TYPE_CONTROLLER_PAK) {
        if (mounted) { cpakfs_unmount(JOYPAD_PORT_1); mounted = 0; }
        return last_state = -1;
    }
    if (mounted) { cpakfs_unmount(JOYPAD_PORT_1); mounted = 0; }   /* pode ter sido trocado */
    if (cpakfs_mount(JOYPAD_PORT_1, "cpak1:/") < 0)
        return last_state = (errno == ENODEV) ? -2 : -1;
    mounted = 1;
    return last_state = 0;
}

/* 0 = tem Pak, 1 = sem Pak */
int n64_card_present(void) { return card_state(0) == -1 ? 1 : 0; }
/* 0 = pronto, 1 = sem Pak, 2 = sem formato */
int n64_card_status(void) { int s = card_state(0); return s == 0 ? 0 : s == -2 ? 2 : 1; }

int n64_card_format(void) {
    if (joypad_get_accessory_type(JOYPAD_PORT_1) != JOYPAD_ACCESSORY_TYPE_CONTROLLER_PAK) return 1;
    if (mounted) { cpakfs_unmount(JOYPAD_PORT_1); mounted = 0; }
    if (cpakfs_format(JOYPAD_PORT_1, false) < 0) return 1;
    return card_state(1) == 0 ? 0 : 1;
}

int n64_card_has_save(void) {
    if (card_state(0) != 0) return 0;
    FILE* f = fopen(SAVE_PATH, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}

/* blocos de 8 KB livres (como no cartao do PS1: no maximo 15) */
int n64_card_free_blocks(void) {
    if (card_state(0) != 0) return 0;
    cpakfs_stats_t st;
    if (cpakfs_get_stats(JOYPAD_PORT_1, &st) < 0) return 0;
    if (st.notes.used >= st.notes.total) return 0;
    int b = (st.pages.total - st.pages.used) / (SAVE_SIZE / 256);
    return b > 15 ? 15 : b;
}

/* 0 = ok, 1 = sem save, 2 = erro */
int n64_card_read(void* buffer, int size) {
    if (card_state(1) != 0) return 2;
    FILE* f = fopen(SAVE_PATH, "rb");
    if (!f) return 1;
    if (size > SAVE_SIZE) size = SAVE_SIZE;
    int n = (int)fread(buffer, 1, (size_t)size, f);
    fclose(f);
    return n == size ? 0 : 2;
}

/* 0 = ok, 1 = cheio, 2 = erro */
int n64_card_write(const void* buffer, int size) {
    if (card_state(1) != 0) return 2;
    if (size > SAVE_SIZE) return 2;
    static uint8_t block[SAVE_SIZE];
    memset(block, 0, sizeof block);
    memcpy(block, buffer, (size_t)size);
    int exists = n64_card_has_save();
    if (!exists && n64_card_free_blocks() < 1) return 1;
    FILE* f = fopen(SAVE_PATH, exists ? "r+b" : "wb");
    if (!f) return errno == ENOSPC || errno == EMFILE ? 1 : 2;
    /* v130: a cpakfs da libdragon trava (assert FAT_IS_TERMINATOR) quando uma escrita so cobre
     * varias paginas de um arquivo que ja existe. Escrevendo sem buffer, uma pagina (256 bytes)
     * por vez, ela so reaproveita a pagina atual e nunca tenta "alocar" uma que ja existe. */
    setvbuf(f, NULL, _IONBF, 0);
    size_t n = 0;
    for (int off = 0; off < SAVE_SIZE; off += 256) {
        if (fwrite(block + off, 1, 256, f) != 256) break;
        n += 256;
    }
    int ok = fclose(f) == 0 && n == sizeof block;
    return ok ? 0 : 2;
}
