#!/usr/bin/env bash
# Monta a ROM de Mega Man X4 para N64 a partir do disco do PROPRIO jogador.
#
#   ./montar.sh "/caminho/Mega Man X4 (USA).bin" x      -> saida/mmx4_x.z64
#   ./montar.sh "/caminho/Mega Man X4 (USA).bin" zero   -> saida/mmx4_zero.z64
#
# Precisa: Linux ou WSL (Ubuntu), toolchain da libdragon instalada (N64_INST),
# git, make, gcc, python3 e ffmpeg. Veja o README.md.
set -euo pipefail

BIN="${1:-}"; PERS="${2:-}"
if [[ -z "$BIN" || ! -f "$BIN" || ( "$PERS" != "x" && "$PERS" != "zero" ) ]]; then
    echo "uso: $0 <disco.bin> <x|zero>"; exit 1
fi
BIN="$(realpath "$BIN")"
RAIZ="$(cd "$(dirname "$0")" && pwd)"
DEPS="$RAIZ/deps"
mkdir -p "$DEPS" "$RAIZ/saida"

# versoes exatas usadas no projeto
MMX4_URL="${MMX4_URL:-https://github.com/sozud/mmx4}";             MMX4_REV=2a2ab38b77282c3a89f259a9a99bff17364e8026
PSYZ_URL="${PSYZ_URL:-https://github.com/sozud/psyz.git}";         PSYZ_REV=4926de3c4c375664f574256931ca88a36a48eb76
LIBDRAGON_URL="${LIBDRAGON_URL:-https://github.com/DragonMinded/libdragon}"; LIBDRAGON_REV=39d0d6096130836a65710da6730290701d060272

[[ -n "${N64_INST:-}" && -x "$N64_INST/bin/mips64-elf-gcc" ]] || {
    echo "ERRO: instale a toolchain da libdragon e defina N64_INST (veja o README)"; exit 1; }
export PATH="$N64_INST/bin:$PATH"
for t in git make gcc python3 ffmpeg; do command -v $t >/dev/null || { echo "ERRO: falta o programa $t"; exit 1; }; done

pegar() {   # pegar <url> <pasta> <commit>
    if [[ ! -d "$2/.git" ]]; then git clone -q "$1" "$2"; fi
    git -C "$2" checkout -q "$3"
}

echo "== 1/5 libdragon"
pegar "$LIBDRAGON_URL" "$DEPS/libdragon" "$LIBDRAGON_REV"
# mesmo ajuste de compilacao usado no projeto (variaveis locais sem preenchimento automatico)
if git -C "$DEPS/libdragon" apply --check "$RAIZ/patches/libdragon.patch" 2>/dev/null; then
    git -C "$DEPS/libdragon" apply "$RAIZ/patches/libdragon.patch"; rm -f "$DEPS/.libdragon_ok"
fi
if [[ ! -f "$N64_INST/mips64-elf/lib/libdragon.a" || ! -f "$DEPS/.libdragon_ok" ]]; then
    (cd "$DEPS/libdragon" && make -j"$(nproc)" install tools-install >/dev/null) && touch "$DEPS/.libdragon_ok"
fi
command -v audioconv64 >/dev/null || { echo "ERRO: audioconv64 nao encontrado em $N64_INST/bin"; exit 1; }

echo "== 2/5 descompilacao (sozud/mmx4) + PSY-Z, com as alteracoes para N64"
if [[ ! -f "$DEPS/.mmx4_ok" ]]; then
    pegar "$MMX4_URL" "$DEPS/mmx4" "$MMX4_REV"
    rm -rf "$DEPS/mmx4/tools/psyz"
    pegar "$PSYZ_URL" "$DEPS/mmx4/tools/psyz" "$PSYZ_REV"
    git -C "$DEPS/mmx4" apply "$RAIZ/patches/mmx4_decomp.patch"
    git -C "$DEPS/mmx4/tools/psyz" apply "$RAIZ/patches/psyz.patch"
    touch "$DEPS/.mmx4_ok"
fi

echo "== 3/5 ferramentas"
gcc -O2 -w -o "$RAIZ/ferramentas/xa2wav" "$RAIZ/ferramentas/xa2wav.c"

echo "== 4/5 dados do seu disco ($PERS)"
python3 "$RAIZ/ferramentas/extrair_dados.py" "$BIN" "$DEPS/mmx4" "$RAIZ/n64/filesystem" "$PERS"

echo "== 5/5 compilando a ROM"
rm -f "$RAIZ/n64/build/mmx4.dfs" "$RAIZ/n64/mmx4.z64"
make -C "$RAIZ/n64" DECOMP="$DEPS/mmx4" LIBDRAGON_SRC="$DEPS/libdragon" -j"$(nproc)" >/dev/null
cp "$RAIZ/n64/mmx4.z64" "$RAIZ/saida/mmx4_$PERS.z64"
echo
echo "PRONTO: saida/mmx4_$PERS.z64"
echo "Copie para o cartao do flashcart. Nao distribua a ROM: ela contem o jogo."
