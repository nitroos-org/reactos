#!/usr/bin/env python3
# PROJECT:     NitroOS host tools
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     Round trip test of pdbtypes
# COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
"""run_test.py [WORKDIR]

Compiles types_test.c with the toolchain's GCC (env CC, default x86_64-w64-mingw32-gcc; i686-w64-mingw32-gcc for i386) twice:
with DWARF into an object, and without into a DLL linked with ld --pdb (binutils 2.40 or later). Runs pdbtypes on the two and
checks the result: with pdbtypes' own reader always, and with llvm-pdbutil (env LLVM_PDBUTIL, else llvm-pdbutil or
llvm-pdbutil-NN on PATH) when present: every member offset and the size of _TEST_OBJECT against the offsetof() values the
compiler wrote into the object, bit field positions, the flattened anonymous union, enumerators, forward references that
resolve, S_UDT and S_GDATA32 records. Exit 0 = pass."""
import glob, os, re, shutil, struct, subprocess, sys

here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(here))
import pdbtypes  # noqa: E402

work = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.getcwd(), 'pdbtypes-test'))
os.makedirs(work, exist_ok=True)
cc = os.environ.get('CC', 'x86_64-w64-mingw32-gcc')
src = os.path.join(here, 'types_test.c')
obj, dll, pdb, out = (os.path.join(work, n) for n in ('types.o', 'types.dll', 'types.pdb', 'typed.pdb'))
fails = []


def check(cond, what):
    print(('ok    ' if cond else 'FAIL  ') + what)
    if not cond:
        fails.append(what)


def run(cmd):
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, universal_newlines=True)
    if r.returncode != 0:
        print(r.stdout)
        sys.exit('command failed: %s' % ' '.join(cmd))
    return r.stdout


run([cc, '-c', '-O2', '-fno-common', '-g', '-gdwarf-4', '-fno-eliminate-unused-debug-types', '-fno-eliminate-unused-debug-symbols', '-o', obj, src])
run([cc, '-shared', '-nostdlib', '-O2', '-fno-common', '-o', dll, src, '-Wl,--pdb=' + pdb, '-Wl,-e,TestEntry' if 'x86_64' in cc else '-Wl,-e,_TestEntry'])
stats = {}
data, conv, missing = pdbtypes.add_types(open(obj, 'rb').read(), open(pdb, 'rb').read(), stats=stats)
open(out, 'wb').write(data)
print('pdbtypes: ' + ' '.join('%s=%s' % kv for kv in sorted(stats.items())))
check(pdbtypes.check(data) == stats['types'], 'own reader: TPI record walk, index range, global hash entries')
check(not missing, 'every global of the test has a public symbol (%s)' % ' '.join(missing))
check(open(pdb, 'rb').read() != data, 'the output differs from the input')
# GUID and age unchanged (PDB information stream)
_, si = pdbtypes.msf_read(open(pdb, 'rb').read())
_, so = pdbtypes.msf_read(data)
check(si[1][:28] == so[1][:28], 'PDB information stream (version, signature, age, GUID) unchanged')
check(si[6 if len(si) > 6 else 1] is not None, 'streams read back')


# --layout-of: read the type records back with a small reader of our own (no llvm-pdbutil needed)
def tpi_records(pdb_data):
    _, st = pdbtypes.msf_read(pdb_data)
    tpi = st[2]
    hsz, tb, te, rb = struct.unpack_from('<IIII', tpi, 4)
    recs, p, ti = {}, hsz, tb
    while p < hsz + rb:
        ln, kind = struct.unpack_from('<HH', tpi, p)
        recs[ti] = (kind, tpi[p + 4:p + 2 + ln])
        p, ti = p + 2 + ln, ti + 1
    return recs, st


def leaf(b, p):
    v = struct.unpack_from('<H', b, p)[0]
    if v < 0x8000:
        return v, p + 2
    fmt = {0x8000: '<b', 0x8001: '<h', 0x8002: '<H', 0x8003: '<i', 0x8004: '<I', 0x8009: '<q', 0x800a: '<Q'}[v]
    return struct.unpack_from(fmt, b, p + 2)[0], p + 2 + struct.calcsize(fmt)


def structure(recs, ti):
    """(name, size, forward reference, [(member, offset, type)]) of an LF_STRUCTURE record"""
    kind, b = recs[ti]
    prop, fl = struct.unpack_from('<HI', b, 2)
    size, p = leaf(b, 16)
    name = b[p:b.index(b'\0', p)].decode()
    members = []
    if not prop & pdbtypes.PROP_FWDREF:
        f = recs[fl][1]
        q = 0
        while q < len(f):
            k = struct.unpack_from('<H', f, q)[0]
            if k != pdbtypes.LF_MEMBER:
                break
            mt = struct.unpack_from('<I', f, q + 4)[0]
            off, q = leaf(f, q + 8)
            e = f.index(b'\0', q)
            members.append((f[q:e].decode(), off, mt))
            q = e + 1
            while q < len(f) and f[q] >= 0xf0:
                q += 1
    return name, size, bool(prop & pdbtypes.PROP_FWDREF), members


def definitions(recs):
    return {s[0]: (ti, s) for ti, s in ((ti, structure(recs, ti)) for ti, (k, _) in recs.items() if k == pdbtypes.LF_STRUCTURE) if not s[2]}


def udt_type(st, name):
    dbi = st[3]
    for off, kind, body in pdbtypes.iter_syms(st[struct.unpack_from('<H', dbi, 20)[0]]):
        if kind == pdbtypes.S_UDT and body[4:body.index(b'\0', 4)] == name.encode():
            return struct.unpack_from('<I', body, 0)[0]
    return None


recs, _ = tpi_records(data)
defs = definitions(recs)
plain_head = defs.get('_TEST_HEAD', (0, ('', 0, False, [])))[1]
check([m[0] for m in plain_head[3]] == ['Self', 'Number'], 'without --layout-of _TEST_HEAD keeps its own members (%s)' % [m[0] for m in plain_head[3]])
laid = pdbtypes.add_types(open(obj, 'rb').read(), open(pdb, 'rb').read(), layout_of={'_TEST_HEAD': '_TEST_FULL'})[0]
check(pdbtypes.check(laid) > 0, '--layout-of: own reader accepts the output')
recs, st = tpi_records(laid)
defs = definitions(recs)
head, full = defs.get('_TEST_HEAD'), defs.get('_TEST_FULL')
check(head is not None and full is not None, '--layout-of: _TEST_HEAD and _TEST_FULL are both defined')
if head and full:
    strip = lambda ms: [(n, o) for n, o, _t in ms]
    check(head[1][1] == full[1][1] and head[1][1] > plain_head[1], '--layout-of: _TEST_HEAD has the size of _TEST_FULL (%d, own %d)' % (head[1][1], plain_head[1]))
    check(strip(head[1][3]) == strip(full[1][3]) and 'Block' in dict(strip(head[1][3])),
          '--layout-of: _TEST_HEAD has the members and offsets of _TEST_FULL (%s)' % strip(head[1][3]))
    check(udt_type(st, 'TEST_HEAD') == head[0], '--layout-of: S_UDT TEST_HEAD names the new _TEST_HEAD definition')
    selft = dict((n, t) for n, _o, t in full[1][3]).get('Self')
    pk, pb = recs.get(selft, (0, b''))
    target = struct.unpack_from('<I', pb, 0)[0] if pk == pdbtypes.LF_POINTER else None
    check(target in recs and structure(recs, target)[0] == '_TEST_HEAD' and structure(recs, target)[2],
          '--layout-of: a pointer to _TEST_HEAD stays a forward reference to _TEST_HEAD')
bad = pdbtypes.add_types(open(obj, 'rb').read(), open(pdb, 'rb').read(), layout_of={'_TEST_HEAD': '_TEST_MISSING'})
recs, _ = tpi_records(bad[0])
check([m[0] for m in definitions(recs)['_TEST_HEAD'][1][3]] == ['Self', 'Number'] and any('_TEST_MISSING' in w for w in bad[1].warnings),
      '--layout-of with an unknown source: a warning, _TEST_HEAD keeps its own layout')

# the offsets the compiler computed: the only constant data of the object
machine, secs = pdbtypes.coff_sections(open(obj, 'rb').read())
rd = [v[:40] for k, v in secs.items() if k == '.rdata' and len(v) >= 40]
check(len(rd) == 1, 'offsetof() table found in the object')
offs = struct.unpack('<10I', rd[0]) if rd else (0,) * 10
names = ['Flags', 'Name', 'Count', 'Data', 'Callback', 'Color', 'Matrix', 'Big', 'Tail']

tool = os.environ.get('LLVM_PDBUTIL') or shutil.which('llvm-pdbutil') or \
    next(iter(sorted(p for d in os.environ.get('PATH', '').split(os.pathsep) for p in glob.glob(os.path.join(d, 'llvm-pdbutil-*')))), None)
if not tool:
    print('llvm-pdbutil not found: checked with the tool\'s own reader only')
else:
    t = run([tool, 'dump', '--types', '--globals', out])
    m = re.search(r'(0x[0-9A-F]+) \| LF_STRUCTURE \[size = \d+\] `_TEST_OBJECT`\n\s+vtable: <no type>, base list: <no type>, field list: (0x[0-9A-F]+)\n\s+options: [^\n]*?, sizeof (\d+)', t)
    check(m is not None, 'llvm-pdbutil: _TEST_OBJECT definition present')
    if m:
        check(int(m.group(3)) == offs[9], '_TEST_OBJECT sizeof %s == %d' % (m.group(3), offs[9]))
        fl = re.search(r'%s \| LF_FIELDLIST \[size = \d+\]\n((?:\s+- [^\n]*\n)+)' % m.group(2), t)
        check(fl is not None, 'field list of _TEST_OBJECT')
        members = dict(re.findall(r'LF_MEMBER \[name = `(\w+)`, Type = [^,]+, offset = (\d+)', fl.group(1))) if fl else {}
        for n, o in zip(names, offs):
            check(int(members.get(n, -1)) == o, 'member %s offset %s == %d' % (n, members.get(n), o))
        check('Active' in members and 'Kind' in members, 'anonymous union and structure flattened (Active, Kind are members)')
    bf = re.findall(r'LF_BITFIELD \[size = \d+\]\n\s+type = [^,]+, bit offset = (\d+), # bits = (\d+)', t)
    check(('0', '1') in bf and ('1', '3') in bf and ('4', '28') in bf, 'bit fields Active 0:1, Kind 1:3, Spare 4:28 (%s)' % bf)
    check('[TestNegative = -5]' in t, 'enumerator with a negative value')
    check('[TestGreen = 2147483647]' in t, 'enumerator 0x7fffffff')
    check(re.search(r'`_TEST_LIST`\n\s+vtable[^\n]*\n\s+options: forward ref \(-> 0x[0-9A-F]+\)', t) is not None,
          'forward reference of _TEST_LIST resolves to its definition')
    check(re.search(r'`_TEST_FORWARD_ONLY`\n\s+vtable[^\n]*\n\s+options: forward ref \(<- 0x|`_TEST_FORWARD_ONLY`\n\s+vtable[^\n]*\n\s+options: forward ref', t) is not None,
          'an incomplete structure stays a forward reference')
    check(re.search(r'S_GDATA32 \[size = \d+\] `TestGlobalObject`\n\s+type = 0x[0-9A-F]+ \(_TEST_OBJECT\)', t) is not None, 'S_GDATA32 TestGlobalObject typed _TEST_OBJECT')
    check(re.search(r'S_UDT \[size = \d+\] `TEST_TYPEDEF_ONLY`', t) is not None, 'S_UDT for a typedef of an unnamed structure')
    check(re.search(r'LF_PROCEDURE', t) is not None and re.search(r'LF_ARGLIST', t) is not None, 'function pointer type')
    check(re.search(r'LF_ARRAY \[size = \d+\]\n\s+size: 24, index type', t) is not None, 'two-dimensional array ULONG[2][3] (24 bytes)')
print('PASS' if not fails else 'FAILED: %d' % len(fails))
sys.exit(1 if fails else 0)
