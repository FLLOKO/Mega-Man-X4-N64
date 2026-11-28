/* decodifica um canal XA (4 bits, 37800 Hz) de um trecho da imagem do CD e grava WAV,
 * mais a lista dos setores (relativos ao inicio do arquivo) e os fins de musica (EOF) */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
static const int K0[4] = {0, 60, 115, 98}, K1[4] = {0, 0, -52, -55};
static int16_t clamp(int v) { return v > 32767 ? 32767 : v < -32768 ? -32768 : v; }
int main(int argc, char** argv) {
    FILE* f = fopen(argv[1], "rb"); long start = atol(argv[2]), n = atol(argv[3]); int ch = atoi(argv[4]);
    FILE* w = fopen(argv[5], "wb"); FILE* m = fopen(argv[6], "w");
    int16_t* pcm = malloc((size_t)n * 2016 * 2 * 2); long frames = 0; int hl[2][2] = {{0}};
    unsigned char s[2352]; long cnt = 0;
    for (long x = 0; x < n; x++) {
        fseek(f, (start + x) * 2352, SEEK_SET); fread(s, 1, 2352, f);
        if (!(s[0x12] & 0x04) || s[0x11] != ch) continue;
        fprintf(m, "%ld %d\n", x, (s[0x12] & 0x80) ? 1 : 0); cnt++;
        int stereo = (s[0x13] & 3) == 1;
        for (int g = 0; g < 18; g++) {
            unsigned char* gp = s + 0x18 + g * 128;
            for (int u = 0; u < 8; u++) {
                int p = gp[4 + u], sh = p & 0xF, fl = (p >> 4) & 3; if (sh > 12) sh = 9;
                int c = stereo ? (u & 1) : 0;
                for (int i = 0; i < 28; i++) {
                    int b = gp[16 + i * 4 + (u >> 1)], nib = (u & 1) ? b >> 4 : b & 0xF;
                    int v = (int16_t)(nib << 12) >> sh;
                    v += (hl[c][0] * K0[fl] + hl[c][1] * K1[fl] + 32) >> 6;
                    v = clamp(v); hl[c][1] = hl[c][0]; hl[c][0] = v;
                    if (stereo) { long fr = frames + (u >> 1) * 28 + i; pcm[fr * 2 + c] = (int16_t)v; }
                    else { long fr = frames + u * 28 + i; pcm[fr * 2] = pcm[fr * 2 + 1] = (int16_t)v; }
                }
            }
            frames += stereo ? 112 : 224;
        }
        if (s[0x12] & 0x80) break;   /* fim da musica */
    }
    uint32_t data = (uint32_t)(frames * 4), rate = 37800;
    fwrite("RIFF", 1, 4, w); uint32_t t = 36 + data; fwrite(&t, 4, 1, w); fwrite("WAVEfmt ", 1, 8, w);
    t = 16; fwrite(&t, 4, 1, w); uint16_t a = 1, c2 = 2, bps = 16, ba = 4; fwrite(&a, 2, 1, w); fwrite(&c2, 2, 1, w);
    fwrite(&rate, 4, 1, w); t = rate * 4; fwrite(&t, 4, 1, w); fwrite(&ba, 2, 1, w); fwrite(&bps, 2, 1, w);
    fwrite("data", 1, 4, w); fwrite(&data, 4, 1, w); fwrite(pcm, 4, (size_t)frames, w);
    fclose(w); fclose(m); printf("%ld setores %ld quadros\n", cnt, frames);
    return 0;
}
