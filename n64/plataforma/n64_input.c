// Plataforma N64 do PSY-Z: controle do N64 -> controle do PS1
#include <libdragon.h>
#include <psyz.h>
#include <libetc.h>
#include <string.h>

void MyPadInit(int mode) { (void)mode; }

/* A=X(pulo) B=Quadrado(tiro) Cv=Bola(dash) C^=Triangulo  L=L1 R=R1 C<=L2 C>=R2  Z=Select */
static u_long read_buttons(void) {
    joypad_buttons_t b = joypad_get_buttons(JOYPAD_PORT_1);
    joypad_inputs_t in = joypad_get_inputs(JOYPAD_PORT_1);
    u_long p = 0;
    if (b.a) p |= PADRdown;
    if (b.b) p |= PADRleft;
    if (b.c_down) p |= PADRright;
    if (b.c_up) p |= PADRup;
    if (b.d_up || in.stick_y > 40) p |= PADLup;
    if (b.d_down || in.stick_y < -40) p |= PADLdown;
    if (b.d_left || in.stick_x < -40) p |= PADLleft;
    if (b.d_right || in.stick_x > 40) p |= PADLright;
    if (b.l) p |= PADL1;
    if (b.r) p |= PADR1;
    if (b.c_left) p |= PADL2;
    if (b.c_right) p |= PADR2;
    if (b.start) p |= PADstart;
    if (b.z) p |= PADselect;
    return p;
}

/* usado pela entrada do jogo (jogo/n64_input_jogo.c) */
unsigned short n64_pad_ps1(void) { joypad_poll(); return (unsigned short)read_buttons(); }

void Psyz_PadsPoll(void) {
    char frame[PSYZ_PAD_BUF_LEN];
    u_long pressed;
    joypad_poll();
    pressed = read_buttons();
    memset(frame, 0, sizeof(frame));
    frame[0] = 0x00;
    frame[1] = (char)PSYZ_CTRL_DIGITAL_PAD;
    frame[2] = (char)(~(pressed >> 8) & 0xFF);
    frame[3] = (char)(~pressed & 0xFF);
    Psyz_PadsSet(0, frame, sizeof(frame));
    memset(frame, 0xFF, sizeof(frame));
    Psyz_PadsSet(1, frame, sizeof(frame));
}
