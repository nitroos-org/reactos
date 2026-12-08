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
