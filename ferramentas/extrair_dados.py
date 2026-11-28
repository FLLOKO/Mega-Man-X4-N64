#!/usr/bin/env python3
"""Gera a pasta filesystem/ da ROM a partir da imagem do disco do PROPRIO jogador.

Nada do jogo vem neste projeto: fases, graficos, sons, musicas e videos sao lidos do
.bin que voce fornecer e convertidos aqui.

Uso:
  python3 extrair_dados.py <disco.bin> <pasta mmx4_decomp> <saida filesystem/> <x|zero>
Precisa no PATH: ffmpeg, audioconv64 (da libdragon) e o xa2wav compilado (ferramentas/).
"""
import hashlib, os, re, shutil, struct, subprocess, sys, tempfile

MD5_USA = '1c425b49bb25c45b3964b2d565dd0ec0'   # Mega Man X4 (USA), .bin de faixa unica

# ---- receitas dos videos (logo, abertura, X 140-143, Zero 144-148) ----
VIDEOS_COMUNS = {
    138: ('scale=256:192', 455),                          # logo da Capcom
    139: ('crop=320:176:0:36,scale=256:144', 352),        # abertura
}
VIDEOS_X = {i: ('crop=320:176:0:36,scale=256:128', 165) for i in range(140, 144)}
VIDEOS_ZERO = {i: ('crop=320:176:0:32,scale=256:128', 110) for i in range(144, 149)}
MUSICAS = range(149, 160)          # arquivos XA (musicas das fases)


def run(cmd, **kw):
    r = subprocess.run(cmd, **kw)
    if r.returncode != 0:
        sys.exit('erro ao rodar: ' + ' '.join(cmd))
    return r


def tabela_arquivos(decomp):
    s = open(os.path.join(decomp, 'src/main/3D88.c')).read()
    i = s.index('#else\nstruct Unk5 D_800F0E18[] = {'); j = s.index('};', i)
    return [tuple(int(x, 16) for x in m) for m in re.findall(
        r'\{ \(s32\)0x([0-9A-F]+)u, \(s32\)0x([0-9A-F]+)u, \(s32\)0x([0-9A-F]+)u \}', s[i:j])]


def conferir_disco(binp):
    print('Conferindo o disco...')
    h = hashlib.md5()
    with open(binp, 'rb') as f:
        for b in iter(lambda: f.read(1 << 22), b''):
            h.update(b)
    if h.hexdigest() != MD5_USA:
        print('  AVISO: o .bin nao e o Mega Man X4 (USA) esperado (md5 %s).' % h.hexdigest())
        print('  O jogo so foi testado com a versao americana. Continuando mesmo assim.')
    else:
        print('  Mega Man X4 (USA): ok')


def fazer_pak(binp, ents, out):
    """so os setores de dados que o jogo le (sem os arquivos grandes de video/musica)"""
    total = os.path.getsize(binp) // 2352
    secs = set(range(0, 28))
    for a, sz, c in ents:
        if sz < 2_000_000:
            for k in range((sz + 2047) // 2048 + 1):
                secs.add(a + k)
    secs = sorted(x for x in secs if x < total)
    with open(binp, 'rb') as src, open(os.path.join(out, 'mmx4.pak'), 'wb') as f:
        f.write(b'X4PK' + struct.pack('<I', len(secs)))
        f.write(struct.pack('<%dI' % len(secs), *secs))
        for x in secs:
            src.seek(x * 2352); f.write(src.read(2352))
    print('  mmx4.pak: %d setores' % len(secs))


def fazer_musicas(binp, ents, out, tmp, xa2wav):
    os.makedirs(os.path.join(out, 'xa'), exist_ok=True)
    mapa = b''; n = 0
    for k in MUSICAS:
        a, sz, c = ents[k]
        nsec = sz // 2336             # setores do arquivo XA (2336 bytes uteis por setor)
        for ch in range(8):
            wav = os.path.join(tmp, 'm%d_%d.wav' % (k, ch)); txt = wav[:-4] + '.txt'
            run([xa2wav, binp, str(a), str(nsec), str(ch), wav, txt], capture_output=True)
            secs = [int(l.split()[0]) for l in open(txt)]
            if not secs:
                continue
            run(['audioconv64', '--wav-resample', '22050', '--wav-compress', 'ulc,mode=abr,bitrate=30',
                 '-o', os.path.join(out, 'xa'), wav], capture_output=True)
            os.remove(wav)
            runs = []
            for x in secs:
                if runs and x == runs[-1][0] + 8 * runs[-1][1]: runs[-1][1] += 1
                else: runs.append([x, 1])
            mapa += struct.pack('>HHIIH', k, ch, a, sz // 2336, len(runs))
            mapa += b''.join(struct.pack('>IH', st, cn) for st, cn in runs)
            n += 1
        print('  musica %d: ok' % k)
    open(os.path.join(out, 'xamap.bin'), 'wb').write(b'XAM2' + struct.pack('>I', n) + mapa)


def fazer_video(binp, ents, i, vf, kbps, out, tmp):
    a, sz, c = ents[i]
    stv = os.path.join(tmp, 'v%d.str' % i); mkv = os.path.join(tmp, 'v%d.mkv' % i)
    with open(binp, 'rb') as f, open(stv, 'wb') as o:
        f.seek(a * 2352); o.write(f.read(sz // 2336 * 2352))
    q = ['ffmpeg', '-nostdin', '-y', '-v', 'error']
    # copia sem perdas (imagem e som exatamente como no disco)
    run(q + ['-i', stv, '-c:v', 'ffv1', '-c:a', 'pcm_s16le', mkv], capture_output=True)
    os.remove(stv)
    mx = kbps * 18 // 10
    p = ['-c:v', 'mpeg1video', '-b:v', '%dk' % kbps, '-maxrate', '%dk' % mx, '-bufsize', '%dk' % mx,
         '-r', '25', '-mbd', 'rd', '-trellis', '2', '-cmp', '2', '-subcmp', '2', '-an']
    log = os.path.join(tmp, 'p%d' % i)
    m1v = os.path.join(out, 'mv', 'v%d.m1v' % i)
    run(q + ['-i', mkv, '-vf', vf] + p + ['-pass', '1', '-passlogfile', log, '-f', 'null', '-'])
    run(q + ['-i', mkv, '-vf', vf] + p + ['-pass', '2', '-passlogfile', log, m1v])
    wav = os.path.join(tmp, 'v%d.wav' % i)
    run(q + ['-i', mkv, '-vn', '-ac', '1', '-ar', '22050', wav])
    run(['audioconv64', '--wav-compress', 'ulc,mode=abr,bitrate=20', '-o', os.path.join(out, 'mv'), wav],
        capture_output=True)
    os.remove(wav); os.remove(mkv)
    print('  video %d: ok' % i)


def main():
    if len(sys.argv) != 5 or sys.argv[4] not in ('x', 'zero'):
        sys.exit(__doc__)
    binp, decomp, out, pers = sys.argv[1:]
    here = os.path.dirname(os.path.abspath(__file__))
    xa2wav = os.path.join(here, 'xa2wav')
    for t in ('ffmpeg', 'audioconv64'):
        if not shutil.which(t):
            sys.exit('falta o programa: ' + t)
    conferir_disco(binp)
    ents = tabela_arquivos(decomp)
    os.makedirs(os.path.join(out, 'mv'), exist_ok=True)
    tmp = tempfile.mkdtemp(prefix='mmx4_')
    try:
        print('Dados do jogo...');  fazer_pak(binp, ents, out)
        print('Musicas...');        fazer_musicas(binp, ents, out, tmp, xa2wav)
        vids = dict(VIDEOS_COMUNS); vids.update(VIDEOS_X if pers == 'x' else VIDEOS_ZERO)
        for f in os.listdir(os.path.join(out, 'mv')):        # tira videos de outra montagem
            if int(f[1:4]) not in vids: os.remove(os.path.join(out, 'mv', f))
        print('Videos (%s)...' % pers.upper())
        for i, (vf, kb) in sorted(vids.items()):
            fazer_video(binp, ents, i, vf, kb, out, tmp)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print('Pronto: ' + out)


if __name__ == '__main__':
    main()
