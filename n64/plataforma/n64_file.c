// Plataforma N64 do PSY-Z: arquivos (memory card emulado em arquivos, via stdio da libdragon)
#include <psyz.h>
#include <psyz/log.h>
#include <stdio.h>
#include <string.h>
#include <kernel.h>
#include <romio.h>

#define MAX_FD 8
static FILE* fds[MAX_FD];

struct DIRENTRY* my_firstfile(char* dirPath, struct DIRENTRY* firstEntry) { (void)dirPath; (void)firstEntry; return NULL; }
struct DIRENTRY* my_nextfile(struct DIRENTRY* outEntry) { (void)outEntry; return NULL; }
long my_format(char* fs) { (void)fs; return 1; }
long my_erase(char* path) { char p[0x100]; Psyz_AdjustPath(p, path, sizeof p); return remove(p) == 0; }

int psyz_open(const char* devname, int flag) {
    char path[0x100];
    const char* mode = "rb";
    int fd;
    Psyz_AdjustPath(path, devname, sizeof path);
    if (flag & FCREAT) mode = "w+b";
    else if (flag & FWRITE) mode = "r+b";
    for (fd = 3; fd < MAX_FD; fd++) if (!fds[fd]) break;
    if (fd >= MAX_FD) return -1;
    fds[fd] = fopen(path, mode);
    return fds[fd] ? fd : -1;
}
int psyz_close(int fd) { if (fd < 0 || fd >= MAX_FD || !fds[fd]) return -1; fclose(fds[fd]); fds[fd] = NULL; return 0; }
long psyz_lseek(long fd, long offset, long flag) {
    if (fd < 0 || fd >= MAX_FD || !fds[fd]) return -1;
    if (fseek(fds[fd], offset, (int)flag) != 0) return -1;
    return ftell(fds[fd]);
}
long psyz_read(long fd, void* buf, long n) { if (fd < 0 || fd >= MAX_FD || !fds[fd]) return -1; return (long)fread(buf, 1, (size_t)n, fds[fd]); }
long psyz_write(long fd, void* buf, long n) { if (fd < 0 || fd >= MAX_FD || !fds[fd]) return -1; return (long)fwrite(buf, 1, (size_t)n, fds[fd]); }
long psyz_ioctl(long fd, long com, long arg) { (void)fd; (void)com; (void)arg; return -1; }
