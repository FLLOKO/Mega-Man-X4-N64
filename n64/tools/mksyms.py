# syms.bin para o perfil no aparelho: (endereco, categoria, nome) de cada funcao,
# categoria pelo arquivo .o de onde a funcao veio (lido do .map do linker)
import subprocess, struct, sys, re, bisect
nm, elf, out = sys.argv[1:4]
mapf = elf[:-4] + '.map' if elf.endswith('.elf') else None
mapf = 'build/mmx4.map'
ranges = []
pend = False
for line in open(mapf, errors='replace'):
    m = re.match(r'^ (\.text\S*)\s*$', line)
    if m: pend = True; continue
    m = re.match(r'^ (?:\.text\S*)?\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S+\.(?:o|a\(.*\)))\s*$', line)
    if m and (pend or line.startswith(' .text')):
        a, s = int(m.group(1), 16), int(m.group(2), 16)
        if a >= 0x80000000 and s: ranges.append((a, a + s, m.group(3)))
    pend = False
ranges.sort()
starts = [r[0] for r in ranges]
ESPERA = {'Psyz_VideoVSync', 'dp_wait', 'display_get', 'display_try_get', 'wait_ticks', 'wait_ms', 'n64_vsync_wait_us'}
def cat(addr, name):
    if name in ESPERA: return 7
    i = bisect.bisect_right(starts, addr) - 1
    o = ranges[i][2] if i >= 0 and addr < ranges[i][1] else ''
    if '/src/main/layers/' in o: return 1
    if '/src/main/' in o: return 0
    if '/src/pc/' in o: return 2
    if '/tools/psyz' in o: return 3
    if 'gfx_core' in o: return 4
    if 'n64_gfx' in o or 'n64_tri' in o: return 5
    if 'build/obj/' in o: return 6
    return 8
ls = subprocess.run([nm, '-n', '--defined-only', elf], capture_output=True, text=True).stdout.splitlines()
ents = []
for l in ls:
    p = l.split()
    if len(p) != 3 or p[1] not in 'Tt': continue
    a = int(p[0], 16) & 0xFFFFFFFF
    if ents and ents[-1][0] == a: continue
    ents.append((a, cat(a, p[2]), p[2][:26].encode()))
with open(out, 'wb') as f:
    for a, c, n in ents: f.write(struct.pack('>IB27s', a, c, n))
from collections import Counter
print('syms', len(ents), Counter(c for _, c, _ in ents))
