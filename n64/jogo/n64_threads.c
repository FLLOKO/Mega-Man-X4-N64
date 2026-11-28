/* Threads do jogo no N64: mesma logica de src/pc/threads.c, com fibras proprias
 * (n64_fiber.S) no lugar de ucontext/Windows fibers. */
#include <malloc.h>
#include "common.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint64_t r[24]; } n64_ctx;
void n64_ctx_switch(n64_ctx* save, n64_ctx* load);
void n64_ctx_start(void);

#define PC_THREAD_COUNT 4
#define PC_THREAD_STACK_SIZE (64 * 1024)

struct PcThread {
    n64_ctx context;
    void (*entry)(void);
    unsigned char* stack;
    int initialized;
    int restart;
};

static struct GameThread game_threads[PC_THREAD_COUNT];
static struct PcThread pc_threads[PC_THREAD_COUNT];
static n64_ctx scheduler_context;
static int current_thread = -1;

struct GameThread* D_801F8300;
unsigned long n64_dbg_ml[8];
extern unsigned long n64_vigia_ticks;

static void thread_main(int slot)
{
    pc_threads[slot].entry();
    game_threads[slot].state = 0;
    pc_threads[slot].initialized = 0;
    current_thread = -1;
    n64_ctx_switch(&pc_threads[slot].context, &scheduler_context);
    abort();
}

static void switch_to_thread(struct PcThread* thread) { n64_ctx_switch(&scheduler_context, &thread->context); }
static void switch_to_scheduler(struct PcThread* thread) { n64_ctx_switch(&thread->context, &scheduler_context); }

static void prepare_thread(int slot)
{
    struct PcThread* thread = &pc_threads[slot];
    uintptr_t top;
    if (thread->stack == NULL) {
        /* alinhada a 8 KB: o topo da pilha cai sempre na mesma posicao do cache de dados
         * (metade de cima), longe dos dados quentes do desenho (metade de baixo) */
        thread->stack = memalign(0x2000, PC_THREAD_STACK_SIZE);
        if (thread->stack == NULL)
            abort();
    }
    memset(&thread->context, 0, sizeof(thread->context));
    top = ((uintptr_t)thread->stack + PC_THREAD_STACK_SIZE - 64) & ~(uintptr_t)15;
    thread->context.r[0] = (uint64_t)(int64_t)(intptr_t)thread_main;   /* s0 */
    thread->context.r[1] = (uint64_t)slot;                              /* s1 */
    {
        uint64_t gp;
        __asm__ volatile("move %0, $28" : "=r"(gp));
        thread->context.r[9] = gp;                                      /* gp */
    }
    thread->context.r[10] = (uint64_t)(int64_t)(intptr_t)top;          /* sp */
    thread->context.r[11] = (uint64_t)(int64_t)(intptr_t)n64_ctx_start; /* ra */
    thread->initialized = 1;
    thread->restart = 0;
}

void mmx4_pc_threads_init(void)
{
    s32 slot;
    for (slot = 0; slot < PC_THREAD_COUNT; slot++) {
        game_threads[slot].state = 0;
        pc_threads[slot].entry = NULL;
        pc_threads[slot].initialized = 0;
        pc_threads[slot].restart = 0;
    }
    D_801F8300 = &game_threads[0];
}

struct GameThread* mmx4_pc_thread_slot(s32 slot) { return &game_threads[slot]; }

void mmx4_pc_thread_create(s32 slot, void (*entry)(void))
{
    pc_threads[slot].entry = entry;
    game_threads[slot].state = 2;
    prepare_thread(slot);
}

void mmx4_pc_thread_run(s32 slot)
{
    struct PcThread* thread = &pc_threads[slot];
    if (thread->entry == NULL || game_threads[slot].state == 0)
        return;
    if (!thread->initialized || thread->restart)
        prepare_thread(slot);
    current_thread = slot;
    D_801F8300 = &game_threads[slot];
    if (slot == 1) n64_dbg_ml[4]++;
    switch_to_thread(thread);
    current_thread = -1;
}

void mmx4_pc_thread_yield(void)
{
    int slot = current_thread;
    if (slot < 0)
        abort();
    switch_to_scheduler(&pc_threads[slot]);
}

void mmx4_pc_thread_close(void)
{
    int slot = current_thread;
    if (slot < 0)
        abort();
    pc_threads[slot].initialized = 0;
    switch_to_scheduler(&pc_threads[slot]);
    abort();
}

void mmx4_pc_thread_replace(void (*entry)(void))
{
    int slot = current_thread;
    if (slot < 0)
        abort();
    pc_threads[slot].entry = entry;
    pc_threads[slot].restart = 1;
    game_threads[slot].state = 2;
    switch_to_scheduler(&pc_threads[slot]);
    abort();
}

#include <stdio.h>
int n64_threads_diag(char* b, int n)
{
    int k = 0;
    for (int i = 0; i < PC_THREAD_COUNT && k < n; i++)
        k += snprintf(b + k, n - k, "%d%c%04lX ", game_threads[i].state, current_thread == i ? '*' : ':',
                      (unsigned long)(uintptr_t)pc_threads[i].entry & 0xFFFF);
    /* pilha da thread do motor (slot 1): enderecos de codigo = onde ela esta parada */
    extern char __text_start[], __text_end[];
    if (pc_threads[1].stack && k < n) {
        uint32_t* sp = (uint32_t*)(uintptr_t)pc_threads[1].context.r[10];
        uint32_t* top = (uint32_t*)(pc_threads[1].stack + PC_THREAD_STACK_SIZE);
        int got = 0;
        { extern void (*engine_update_funcs[13])(void*); extern void (*D_800F44A8[])(void*);
          k += snprintf(b + k, n - k, "\ns0 %08lX s1 %08lX s2 %08lX\ntab1 %05lX passo6 %08lX\nt%d ra %05lX pilha",
            (unsigned long)pc_threads[1].context.r[0], (unsigned long)pc_threads[1].context.r[1], (unsigned long)pc_threads[1].context.r[2],
            (unsigned long)(uintptr_t)engine_update_funcs[1] & 0xFFFFF, (unsigned long)(uintptr_t)D_800F44A8[6],
            game_threads[1].timer, (unsigned long)(pc_threads[1].context.r[11] & 0xFFFFF)); }
        if ((unsigned char*)sp >= pc_threads[1].stack && sp < top)
            for (; sp < top && got < 9 && k < n; sp++)
                if (*sp >= (uint32_t)(uintptr_t)__text_start && *sp < (uint32_t)(uintptr_t)__text_end) {
                    k += snprintf(b + k, n - k, " %05lX", (unsigned long)(*sp & 0xFFFFF)); got++;
                }
    }
    if (k < n) k += snprintf(b + k, n - k, "\nlaco %lu a %lu b %lu c %lu run1 %lu fb %lu es1 %lu vg %lu",
        n64_dbg_ml[0], n64_dbg_ml[1], n64_dbg_ml[2], n64_dbg_ml[3], n64_dbg_ml[4], n64_dbg_ml[5], n64_dbg_ml[6], n64_vigia_ticks);
    return k;
}

/* v95: o som (mixer + opus da libdragon) usa muita pilha (o opus aloca na pilha). O VSync
 * pode ser chamado de dentro das threads do jogo, que tem pilha de 64 KB; para nao estourar,
 * o trabalho do som roda numa pilha propria de 128 KB. */
#define AUDIO_STACK_SIZE (64 * 1024)
static n64_ctx audio_ctx, audio_caller;
static unsigned char* audio_stack;
static void (*audio_fn)(void);
static void audio_entry(int unused)
{
    (void)unused;
    for (;;) {
        audio_fn();
        n64_ctx_switch(&audio_ctx, &audio_caller);
    }
}
void n64_call_on_audio_stack(void (*fn)(void))
{
    if (!audio_stack) {
        audio_stack = memalign(16, AUDIO_STACK_SIZE);
        if (!audio_stack) { fn(); return; }
        memset(&audio_ctx, 0, sizeof audio_ctx);
        uintptr_t top = ((uintptr_t)audio_stack + AUDIO_STACK_SIZE - 64) & ~(uintptr_t)15;
        audio_ctx.r[0] = (uint64_t)(int64_t)(intptr_t)audio_entry;
        audio_ctx.r[1] = 0;
        { uint64_t gp; __asm__ volatile("move %0, $28" : "=r"(gp)); audio_ctx.r[9] = gp; }
        audio_ctx.r[10] = (uint64_t)(int64_t)(intptr_t)top;
        audio_ctx.r[11] = (uint64_t)(int64_t)(intptr_t)n64_ctx_start;
    }
    audio_fn = fn;
    n64_ctx_switch(&audio_caller, &audio_ctx);
}

/* v114: roda fn numa pilha temporaria grande (o video usa bem mais pilha que as threads do
 * jogo tem); a pilha e liberada no fim */
static n64_ctx big_ctx, big_caller;
static void (*big_fn)(void);
static void big_entry(int unused)
{
    (void)unused;
    big_fn();
    n64_ctx_switch(&big_ctx, &big_caller);
    for (;;) {}
}
void n64_call_on_big_stack(void (*fn)(void), int size)
{
    unsigned char* st = memalign(16, size);
    if (!st) { fn(); return; }
    memset(&big_ctx, 0, sizeof big_ctx);
    uintptr_t top = ((uintptr_t)st + size - 64) & ~(uintptr_t)15;
    big_ctx.r[0] = (uint64_t)(int64_t)(intptr_t)big_entry;
    big_ctx.r[1] = 0;
    { uint64_t gp; __asm__ volatile("move %0, $28" : "=r"(gp)); big_ctx.r[9] = gp; }
    big_ctx.r[10] = (uint64_t)(int64_t)(intptr_t)top;
    big_ctx.r[11] = (uint64_t)(int64_t)(intptr_t)n64_ctx_start;
    big_fn = fn;
    n64_ctx_switch(&big_caller, &big_ctx);
    free(st);
}
