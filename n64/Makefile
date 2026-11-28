# Mega Man X4 para N64 — descompilacao (sozud/mmx4) + PSY-Z + libdragon
# Use o montar.sh na raiz do projeto (ele prepara tudo e chama este Makefile).
#   make DECOMP=/caminho/mmx4_decomp LIBDRAGON_SRC=/caminho/libdragon -j4
DECOMP   ?= ../mmx4_decomp
LIBDRAGON_SRC ?= ../libdragon
PSYZ     := $(DECOMP)/tools/psyz/psyz
BUILD_DIR := build
include $(N64_INST)/include/n64.mk
# script do linker com o caminho quente do desenho agrupado no inicio do .text
N64_LDFLAGS := $(subst -Tn64.ld,-T$(CURDIR)/ld/n64_hot.ld,$(N64_LDFLAGS)) --wrap memset --wrap malloc_uncached

GAME_SRCS := $(wildcard $(DECOMP)/src/main/*.c $(addprefix $(DECOMP)/src/main/,$(addsuffix /*.c,data effects items layers mains misc quads shots unks visuals weapons)))
PC_SRCS   := $(addprefix $(DECOMP)/src/pc/,bg_tile_cache.c loading.c memcard.c objectlog.c oracle.c placeholder.c renderlog.c saturn_heat.c saturn_music.c scratchpad.c screenshot.c stubs.c)
PSYZ_SRCS := $(addprefix $(PSYZ)/,$(shell cat psyz_srcs.txt)) $(PSYZ)/src/psyz/libgte_sw_sqrt.c $(PSYZ)/src/psyz/psyz_spu.c
N64_SRCS  := n64_main.c $(wildcard plataforma/*.c) $(wildcard jogo/*.c)
N64_ASM   := $(wildcard jogo/*.S)

GAME_OBJS := $(patsubst %.c,$(BUILD_DIR)/obj/%.o,$(subst $(DECOMP)/,decomp/,$(GAME_SRCS) $(PC_SRCS)))
$(GAME_OBJS): CFLAGS += $(GAME_EXTRA)
ALL_SRCS := $(GAME_SRCS) $(PC_SRCS) $(PSYZ_SRCS) $(N64_SRCS)
OBJS := $(patsubst %.c,$(BUILD_DIR)/obj/%.o,$(subst $(DECOMP)/,decomp/,$(ALL_SRCS))) $(patsubst %.S,$(BUILD_DIR)/obj/%.o,$(N64_ASM))

DEFS := -DMMX4_PC=1 -D__psyz=1 -DSKIP_MDEC=1 -DVERSION_US=1 -DMMX4_N64=1 -DMMX4_BIG_ENDIAN=1 -DMMX4_ARC_HOOKS=1 -DSEM_MEDIDOR=1
INCS := -I$(DECOMP)/include -I$(PSYZ)/include -iquote $(PSYZ)/src/psp
CFLAGS += $(EXTRA_CFLAGS) $(DEFS) $(INCS) -G0 -fno-strict-aliasing -w -Os -ftrivial-auto-var-init=uninitialized -Wno-error=incompatible-pointer-types -Wno-error=int-conversion -Wno-error=implicit-function-declaration -Wno-error=return-mismatch -fpermissive

PSYZ_CFLAGS := -D__psyz=1 -DMMX4_N64=1 -I$(PSYZ)/include -iquote $(PSYZ)/src/psp -G0 -fno-strict-aliasing -w -Os -ftrivial-auto-var-init=uninitialized -Wno-error=incompatible-pointer-types -Wno-error=int-conversion -Wno-error=implicit-function-declaration -Wno-error=return-mismatch

all: mmx4.z64

# o PSY-Z compila so com os proprios cabecalhos (como no CMake dele)
$(BUILD_DIR)/obj/decomp/tools/%.o: $(DECOMP)/tools/%.c
	@mkdir -p $(dir $@)
	@echo "    [PSYZ] $*"
	@$(N64_CC) -c $(N64_CFLAGS) $(PSYZ_CFLAGS) -MMD -o $@ $<

$(BUILD_DIR)/obj/decomp/%.o: $(DECOMP)/%.c
	@mkdir -p $(dir $@)
	@echo "    [CC] $*"
	@$(N64_CC) -c $(N64_CFLAGS) $(CFLAGS) -MMD -o $@ $<

$(BUILD_DIR)/obj/%.o: %.c
	@mkdir -p $(dir $@)
	@echo "    [CC] $*"
	@$(N64_CC) -c $(N64_CFLAGS) $(CFLAGS) -MMD -o $@ $<

$(BUILD_DIR)/obj/%.o: %.S
	@mkdir -p $(dir $@)
	@echo "    [AS] $*"
	@$(N64_CC) -c $(N64_ASFLAGS) -o $@ $<

$(BUILD_DIR)/mmx4.elf: $(OBJS)
mmx4.z64: N64_ROM_TITLE = "MEGAMAN X4"
mmx4.z64: $(BUILD_DIR)/mmx4.dfs
$(BUILD_DIR)/mmx4.dfs: $(wildcard filesystem/*) filesystem/syms.bin
# tabela de simbolos para o perfil no aparelho (fica no DFS: nao muda os enderecos do .elf)
filesystem/syms.bin: $(BUILD_DIR)/mmx4.elf
	@python3 tools/mksyms.py $(N64_INST)/bin/mips64-elf-nm $< $@

clean:
	rm -rf $(BUILD_DIR) mmx4.z64
-include $(shell find $(BUILD_DIR) -name '*.d' 2>/dev/null)
.PHONY: all clean

$(BUILD_DIR)/obj/plataforma/mpeg1_small.o: CFLAGS += -I$(LIBDRAGON_SRC)/src -I$(LIBDRAGON_SRC)/src/video -I$(LIBDRAGON_SRC)/include
