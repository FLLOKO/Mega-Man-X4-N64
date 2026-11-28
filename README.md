# Mega Man X4 para Nintendo 64

Port não oficial de **Mega Man X4** (PlayStation) para o Nintendo 64, feito sobre a
descompilação [sozud/mmx4](https://github.com/sozud/mmx4), a camada de compatibilidade
[PSY-Z](https://github.com/sozud/psyz) e a biblioteca [libdragon](https://github.com/DragonMinded/libdragon).

> **Este repositório NÃO contém o jogo.** Não há ROM, gráficos, sons, músicas nem vídeos
> aqui. Você monta a ROM a partir da **sua própria cópia** do disco (Mega Man X4, versão
> americana). Não compartilhe a ROM gerada: ela contém o jogo da Capcom.

## O que funciona

- Campanha completa com X e com Zero, testada do começo ao fim no console de verdade.
- Duas ROMs: **X** (vídeos do X) e **Zero** (vídeos do Zero). O save é o mesmo nas duas.
- Vídeos do jogo dentro da ROM (MPEG-1), que podem ser pulados com START.
- Músicas, efeitos sonoros e jingles.
- Save no Controller Pak.
- Velocidade ajustada por trecho de cada fase (o jogo pula quadros de desenho só onde
  pesaria, e a lógica continua a 60).

## Requisitos

- **Nintendo 64 com Expansion Pak** (obrigatório).
- Um flashcart que rode ROMs de 64 MB (testado num Super 64 Plus, clone de EverDrive).
- A imagem do disco **Mega Man X4 (USA)** em um único `.bin` (MODE2/2352). O montador
  confere o md5 (`1c425b49bb25c45b3964b2d565dd0ec0`) e avisa se for diferente.
- Linux ou **WSL2 com Ubuntu** no Windows.

## Como montar a ROM

### 1. Preparar o Linux/WSL

```bash
sudo apt update
sudo apt install build-essential git python3 ffmpeg libpng-dev
```

### 2. Instalar a toolchain da libdragon

Baixe o pacote `.deb` da toolchain na página de
[releases da libdragon](https://github.com/DragonMinded/libdragon/releases/tag/toolchain-continuous-prerelease)
e instale com `sudo dpkg -i` (o nome do arquivo pode variar). Ele instala em `/opt/libdragon`
e define a variável `N64_INST`. Feche e abra o terminal e confira:

```bash
echo $N64_INST      # deve mostrar /opt/libdragon
```

Na primeira montagem o script baixa e instala a libdragon na versão usada no projeto
(pode pedir a senha do `sudo` se `/opt/libdragon` não for gravável pelo seu usuário).

### 3. Montar

```bash
git clone https://github.com/SEU_USUARIO/mmx4-n64
cd mmx4-n64
./montar.sh "/caminho/Mega Man X4 (USA).bin" x       # ROM do X
./montar.sh "/caminho/Mega Man X4 (USA).bin" zero    # ROM do Zero
```

A ROM sai em `saida/mmx4_x.z64` ou `saida/mmx4_zero.z64`. A primeira vez demora mais
(baixa e compila tudo); a conversão dos vídeos leva alguns minutos.

### 4. Jogar

Copie a `.z64` para o cartão do flashcart e rode com o Expansion Pak instalado.

## O que o montador faz

1. Baixa a libdragon, a descompilação e o PSY-Z nas versões exatas usadas no projeto.
2. Aplica as alterações para N64 (`patches/`).
3. Lê o **seu** disco e gera a pasta `n64/filesystem/`:
   - `mmx4.pak`: os setores de dados que o jogo lê (fases, gráficos, sons);
   - `xa/` e `xamap.bin`: as músicas, convertidas para wav64 (22050 Hz);
   - `mv/`: os vídeos, convertidos para MPEG-1 + áudio wav64.
4. Compila e gera a ROM.

| Vídeo | Resolução | Taxa |
|---|---|---|
| Logo da Capcom (138) | 256x192 | 455 kbps |
| Abertura (139) | 256x144 | 352 kbps |
| X (140 a 143) | 256x128 | 165 kbps |
| Zero (144 a 148) | 256x128 | 110 kbps |

## Estrutura

```
montar.sh                 montador
ferramentas/              extração e conversão dos dados do disco
patches/                  alterações na descompilação, no PSY-Z e na libdragon
n64/                      código do port (vídeo, áudio, save, controle, desenho)
```

## Problemas conhecidos

- Já foi visto, em versões de teste, alguns gráficos sumirem depois de muito tempo jogando
  (por exemplo, os meteoros na fase do Magma Dragoon). A causa não foi confirmada e o
  problema não foi reproduzido na versão atual. **Se acontecer, salve, desligue e ligue o
  console: reiniciar o jogo resolve.** Depois, se puder, abra uma Issue contando a fase e
  quanto tempo de jogo tinha.
- O cartão SD não é lido em alguns flashcarts clones; por isso tudo fica dentro da ROM.

## Créditos

- Descompilação de Mega Man X4: [sozud/mmx4](https://github.com/sozud/mmx4) e colaboradores.
- PSY-Z: [sozud/psyz](https://github.com/sozud/psyz).
- libdragon: [DragonMinded/libdragon](https://github.com/DragonMinded/libdragon).
- Mega Man X4 é © Capcom. Este projeto não tem ligação com a Capcom nem com a Nintendo.

## Licença

O código deste repositório é distribuído sob a **GNU AGPL-3.0** (a mesma licença da
descompilação em que ele se baseia). Veja `LICENSE`. O PSY-Z é MIT e a libdragon é de
domínio público.
