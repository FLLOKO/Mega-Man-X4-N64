/* Entrada do jogo no N64: substitui src/pc/input.c (teclado/replays do PC).
 * O jogo chama mmx4_pc_input_update() uma vez por quadro com o pacote do controle. */
#include "common.h"

static unsigned long frame_number;
int mmx4_pc_hide_background;

unsigned short n64_pad_ps1(void);   /* plataforma/n64_input.c */

void mmx4_pc_input_update(u8* pad_buffer) {
    u16 buttons = n64_pad_ps1();
    pad_buffer[0] = 0;
    pad_buffer[1] = 0x41;
    pad_buffer[2] = (u8)(~buttons >> 8);
    pad_buffer[3] = (u8)~buttons;
    frame_number++;
}

unsigned long mmx4_pc_frame_number(void) { return frame_number; }
u16 mmx4_pc_player_poke_input(void) { return 0; }
void mmx4_pc_player_dump(long frame) { (void)frame; }

/* sem replays no N64: os mesmos valores que o PC devolve quando nao ha replay */
int mmx4_pc_replay_active(void) { return 0; }
long mmx4_pc_replay_frame(void) { return -1; }
int mmx4_pc_replay_complete(void) { return 0; }
int mmx4_pc_replay_exit_requested(void) { return 0; }
int mmx4_pc_replay_cd_load_scheduled(void) { return 0; }
int mmx4_pc_replay_cd_load_due(int input_phase) { (void)input_phase; return 1; }
unsigned long mmx4_pc_replay_consumed(void) { return 0; }
int mmx4_pc_replay_cd_load_pending(void) { return 0; }
int mmx4_pc_replay_xa_stop_due(void) { return 0; }
int mmx4_pc_replay_xa_start_ready(void) { return 1; }
void mmx4_pc_replay_xa_start_done(void) {}
void mmx4_pc_replay_xa_stop_consume(void) {}
void mmx4_pc_replay_cd_load_consume(void) {}

/* variaveis de linha de comando do PC (main.c de la) */
s32 mmx4_pc_sfx_group = -1;
u32 mmx4_pc_sfx_index;
const char* mmx4_pc_sfx_raw;
u32 mmx4_pc_sfx_frames = 360;
const char* mmx4_pc_replay_path;

/* diagnostico (4a linha do overlay): tela, fade e threads */
#include <stdio.h>
extern int gfx_core_disp_on(void);
extern unsigned long gfx_core_blank_frames;
int n64_threads_diag(char* b, int n);
extern unsigned long n64_dbg_cs6[4];
void n64_diag_text(char* b, int n) {
    int k = snprintf(b, n, "tela %d(%lu) tr %d/%d f %d,%d,%d cd %02X\nth ",
        gfx_core_disp_on(), gfx_core_blank_frames,
        main_bss_state.transition.active, main_bss_state.transition.fade_amount,
        D_8016DEA0.unk0, D_8016DEA0.unk2, D_8016DEA0.unk4, (unsigned)D_801406AC);
    if (k > 0 && k < n) k += n64_threads_diag(b + k, n - k);
    if (k > 0 && k < n) snprintf(b + k, n - k, "\nmotor %d.%d.%d fase %d.%d E %d 5F %d per %d\ncs6 %lu %lu %lu %lu",
        engine_obj.state, engine_obj.unk1, engine_obj.unk2, engine_obj.stage, engine_obj.substage,
        engine_obj.unkE, engine_obj.unk5F, engine_obj.cur_character,
        n64_dbg_cs6[0], n64_dbg_cs6[1], n64_dbg_cs6[2], n64_dbg_cs6[3]);
}
