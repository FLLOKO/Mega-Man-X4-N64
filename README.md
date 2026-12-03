# Mega Man X4 para Nintendo 64

Port não oficial de **Mega Man X4** (PlayStation) para o Nintendo 64, feito sobre a
descompilação [sozud/mmx4](https://github.com/sozud/mmx4), a camada de compatibilidade
[PSY-Z](https://github.com/sozud/psyz) e a biblioteca [libdragon](https://github.com/DragonMinded/libdragon).


[![Listed on PlayPorted](https://playported.com/badge.svg)](https://playported.com/ports/2835-mega-man-x4/)


> **Este repositório NÃO contém o jogo.** Não há ROM, gráficos, sons, músicas nem vídeos
> aqui. Você monta a ROM a partir da **sua própria cópia** do disco (Mega Man X4, versão
> americana). Não compartilhe a ROM gerada: ela contém o jogo da Capcom.
> ROMs prontas encontradas na internet não são oficiais e não têm ligação com este projeto. Eu não distribuo nem autorizo a distribuição de ROMs.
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
git clone https://github.com/FLLOKO/Mega-Man-X4-N64
cd Mega-Man-X4-N64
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

| Vídeo | Resolução | ROM do X | ROM do Zero |
|---|---|---|---|
| Logo da Capcom (138) | 256x192 | 455 kbps | 455 kbps |
| Abertura (139) | 256x144 | 352 kbps | 352 kbps |
| Missões, meio da campanha (141, dos dois personagens) | 256x128 | 227 kbps | 114 kbps |
| Vídeos do X (140, 142, 143) | 256x128 | 227 kbps | — |
| Vídeos do Zero (144 a 148) | 256x128 | — | 114 kbps |
| Som dos vídeos (22 kHz) | | 64 kbps | 48 kbps |

A ROM do Zero tem quase 11 minutos de vídeo (a do X, 7), por isso as taxas dela são menores:
as duas ocupam o cartucho inteiro de 64 MB.

## Estrutura

```
montar.sh                 montador
ferramentas/              extração e conversão dos dados do disco
patches/                  alterações na descompilação, no PSY-Z e na libdragon
n64/                      código do port (vídeo, áudio, save, controle, desenho)
```

## Problemas conhecidos

- Nos trechos mais pesados o N64 desenha menos quadros por segundo (55 a 30) para manter o
  jogo na velocidade certa; a lógica e o controle continuam a 60. Isso pode passar uma
  sensação de resposta mais lenta nesses trechos.
- O cartão SD não é lido em alguns flashcarts clones; por isso tudo fica dentro da ROM.
- corrigido gráficos que sumiam no segundo cenário do Magman Dragon
- corrigido vídeos que eram pulados automaticamente.

Achou outro problema? Abra uma Issue contando a fase, o personagem e, se puder, uma foto.

## Créditos

- Descompilação de Mega Man X4: [sozud/mmx4](https://github.com/sozud/mmx4) e colaboradores.
- PSY-Z: [sozud/psyz](https://github.com/sozud/psyz).
- libdragon: [DragonMinded/libdragon](https://github.com/DragonMinded/libdragon).
- Mega Man X4 é © Capcom. Este projeto não tem ligação com a Capcom nem com a Nintendo.

## Licença

O código deste repositório é distribuído sob a **GNU AGPL-3.0** (a mesma licença da
descompilação em que ele se baseia). Veja `LICENSE`. O PSY-Z é MIT e a libdragon é de
domínio público.
