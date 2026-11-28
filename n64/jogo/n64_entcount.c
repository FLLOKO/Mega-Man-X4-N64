/* contagem de objetos do jogo (ativos / na tela) para o perfil: so le, nao muda nada */
#include "common.h"
#include <stdio.h>
#define CNT(arr, n, sz) do { const unsigned char* b = (const unsigned char*)(arr); \
    for (int i = 0; i < (n); i++) { const struct ObjectHeader* h = (const void*)(b + i * (sz)); \
        if (h->active) { a++; if (h->on_screen) o++; } } } while (0)
/* out: [0]=ativos [1]=na tela, por grupo: main misc efeito item tiro visual arma unk */
void n64_ent_count(int out[16]) {
    int a, o;
#define G(k, arr, n) a = o = 0; CNT(arr, n, sizeof((arr)[0])); out[k*2] = a; out[k*2+1] = o;
    G(0, main_objects, 0x30)
    G(1, misc_objects, 0x40)
    G(2, effect_objects, 0x20)
    G(3, item_objects, 0x20)
    G(4, shot_objects, 0x20)
    G(5, visual_objects, 0x20)
    G(6, weapon_objects, 0x10)
    G(7, unk_objects, UNK_OBJECT_COUNT)
}

/* diagnostico da morte de chefe: efeito 26 (explosao do chefe) e chefes em estado de morte */
extern u16 g_FilterAmountR;
unsigned long n64_bad_sprite_obj, n64_bad_sprite_ptr, n64_bad_sprite_n;
static const char* n64_obj_group(unsigned long a) {
#define GR(arr, nm) if (a >= (unsigned long)&arr[0] && a < (unsigned long)&arr[sizeof(arr)/sizeof(arr[0])]) return nm;
    GR(main_objects, "main") GR(misc_objects, "misc") GR(effect_objects, "efeito") GR(item_objects, "item")
    GR(shot_objects, "tiro") GR(visual_objects, "visual") GR(weapon_objects, "arma") GR(unk_objects, "unk")
    return "?";
}
int n64_boss_diag(char* out, int n) {
    int k = 0; out[0] = 0;
    if (n64_bad_sprite_n) {
        const struct ObjectHeader* h = (const void*)n64_bad_sprite_obj;
        k += snprintf(out + k, n - k, "sprite ruim %s id%d st%d p%08lX x%lu\n", n64_obj_group(n64_bad_sprite_obj), h->id, h->state, n64_bad_sprite_ptr, n64_bad_sprite_n);
    }
    for (int i = 0; i < 0x20; i++) {
        struct EffectObj* e = &effect_objects[i];
        if (e->active && e->id == 0x1A && k < n)
            k += snprintf(out + k, n - k, "fx26 a%02X s%d t%d u7 %d fR%d\n", (u8)e->active, e->state, e->ext.effect_26.timer, e->unk7, g_FilterAmountR);
    }
    for (int i = 0; i < 0x30; i++) {
        struct MainObj* m = &main_objects[i];
        if (m->active && m->id == 8 && k < n)
            k += snprintf(out + k, n - k, "ereg a%02X st%d %d %d u7 %d\n", (u8)m->active, m->state, m->unk5, m->unk6, m->unk7);
    }
    for (int i = 0; i < 0x40; i++) {
        struct MiscObj* m = &misc_objects[i];
        if (m->active && m->id == 0x2E && k < n) {
            int bx = background_objects[g_Player.bg_offset].x_pos.i.hi, px = g_Player.x_pos.i.hi;
            k += snprintf(out + k, n - k, "pos s%d %d bg%d alvo%d dlg%d\n", m->state, m->unk5, bx, px - 0x30, (int)abc_object.unkC);
        }
    }
    {   /* tela de arma nova: textos (misc 0x2D) */
        int shown = 0;
        for (int i = 0; i < 0x40 && k < n && shown < 3; i++) {
            struct MiscObj* m = &misc_objects[i];
            if (!m->active || m->id != 0x2D) continue;
            k += snprintf(out + k, n - k, "txt%d s%d %d x%d y%d p%08lX q%d\n", m->unk2, m->state, m->unk5, m->x_pos.i.hi, m->y_pos.i.hi,
                (unsigned long)(uintptr_t)m->unk3C, m->animation_step.fields.frame_index);
            shown++;
        }
    }
    if ((k > 0 || engine_obj.unkF) && k < n) {
        k += snprintf(out + k, n - k, "X st%d %d %d scr%d a%d fim%d eng%d trava%d\n", g_Player.state, g_Player.unk5, g_Player.unk6,
            (int)g_Player.script_state, (int)g_Player.script_action, (int)engine_obj.unkF, (int)engine_obj.state, (int)engine_obj.gameplay_locked);
        extern unsigned char n64_cf_last_script; extern unsigned short n64_cf_kills;
        if (k < n) k += snprintf(out + k, n - k, "filtro cenario %d removido %d", n64_cf_last_script, n64_cf_kills);
    }
    return k;
}
unsigned long n64_drop_sprite;
