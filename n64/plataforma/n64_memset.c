/* memset com atalho para memoria sem cache (KSEG1), como os buffers de comandos do RSP
 * que a libdragon zera a cada troca: la cada escrita vai direto para a RDRAM, entao
 * escrever 8 bytes por vez (sd) em vez de 4 (sw) corta o numero de escritas pela metade. */
#include <stdint.h>
#include <stddef.h>
void* __real_memset(void* s, int c, size_t n);
void* __wrap_memset(void* s, int c, size_t n) {
    uintptr_t a = (uintptr_t)s;
    if (n >= 64 && (a & 0xE0000000u) == 0xA0000000u && !(a & 7) && !(n & 7)) {
        uint64_t v = (uint8_t)c; v |= v << 8; v |= v << 16; v |= v << 32;
        volatile uint64_t* p = (volatile uint64_t*)s;
        volatile uint64_t* e = (volatile uint64_t*)(a + n);
        while (p + 4 <= e) { p[0] = v; p[1] = v; p[2] = v; p[3] = v; p += 4; }
        while (p < e) *p++ = v;
        return s;
    }
    return __real_memset(s, c, n);
}
