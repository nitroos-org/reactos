#!/usr/bin/env python3
# nu_components_check.py TREE -- the engine's component table (nu_plan.c) says what boot/bootdata/components.inf says
import re, sys

tree = sys.argv[1]
inf = open(tree + '/boot/bootdata/components.inf', encoding='utf-8').read().replace('\\\r\n', ' ').replace('\\\n', ' ')
ids, files, section = [], {}, None
for line in inf.splitlines():
    line = line.strip()
    if line.startswith('['):
        section = line.strip('[]')
    elif section == 'Components' and '=' in line:
        ids.append(line.split('=')[0].strip())
    elif section and re.match(r'Files\s*=', line):
        files[section] = sorted(f.strip().replace('\\', '/').lower() for f in line.split('=', 1)[1].split(',') if f.strip())
want = {i: files.get(i, []) for i in ids}

src = open(tree + '/base/system/nitro-update/nu_plan.c', encoding='utf-8').read()
table = src[src.index('components[] =') : src.index('const char *nu_component_id')]
have = {}
for block in re.findall(r'\{ ("[^}]*") \}', table):
    parts = re.findall(r'"([^"]*)"', block)
    have[parts[0]] = sorted(''.join(parts[1:]).split())

bad = [i for i in sorted(set(want) | set(have)) if want.get(i) != have.get(i)]
for i in bad:
    print('%s: components.inf %s\n%s  nu_plan.c      %s' % (i, want.get(i), ' ' * len(i), have.get(i)))
# the engine matches '*' only as the end of a pattern
for i, pats in want.items():
    for p in pats:
        if '?' in p or '*' in p[:-1]:
            print('%s: the engine cannot match the pattern %s' % (i, p))
            bad.append(i)
print('components table: %s' % ('DIFFERS' if bad else 'ok, %d components' % len(want)))
sys.exit(1 if bad else 0)
