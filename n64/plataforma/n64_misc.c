// Plataforma N64 do PSY-Z: funcoes de PC que nao fazem sentido aqui
#include <psyz.h>
#include <psyz/log.h>
#include <libgpu.h>
#include <stdarg.h>
#include <stdio.h>
#include "../draw.h"

void Psyz_SetTitle(const char* str) { (void)str; }
void Psyz_SetWindowScale(int scale) { (void)scale; }
int Psyz_QuitRequested(void) { return 0; }
int Psyz_VideoSetInternalResolution(unsigned multiplier) { return multiplier == 1 ? 0 : -1; }
unsigned Psyz_VideoGetInternalResolution(void) { return 1; }
int Draw_SetHorizontalGrid(unsigned int source_width, unsigned int target_width) {
    if (source_width == 0 || target_width == 0) return -1;
    return source_width == target_width ? 0 : -1;
}
int Psyz_DebugServer(int port) { (void)port; return -1; }
void Psyz_DebugServerStop(void) {}

extern void n64_log_line(const char* line);
void psyz_log(unsigned int level, const char* file, unsigned int line,
              const char* func, const char* fmt, ...) {
    static const char levels[] = "DIWE";
    char buf[256];
    int n;
    va_list args;
    if (level == 0) return;                      /* debug: muito verboso */
    va_start(args, fmt);
    n = snprintf(buf, sizeof buf, "[%c] %s: ", level < 4 ? levels[level] : '?', func);
    if (n > 0 && n < (int)sizeof buf) vsnprintf(buf + n, sizeof buf - (size_t)n, fmt, args);
    va_end(args);
    n64_log_line(buf);
}
