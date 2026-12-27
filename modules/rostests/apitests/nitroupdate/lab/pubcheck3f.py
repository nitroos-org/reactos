#!/usr/bin/env python3
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
"""pubcheck3f.py NITRO_PUBLISH NU_PLAN_C -- checks of the publisher's own tests of what it publishes, without a build directory: reactos.inf names kept
once per install path, destinations that collapse refused, destinations in no directory of the engine's table refused. Exit 0 when all hold."""
import importlib.machinery, importlib.util, os, sys, tempfile
ld = importlib.machinery.SourceFileLoader("np", sys.argv[1]); sp = importlib.util.spec_from_loader("np", ld); m = importlib.util.module_from_spec(sp); ld.exec_module(m)
tab = m.read_dir_table(sys.argv[2]); bad = 0
def check(ok, what):
    global bad
    print(("ok   " if ok else "FAIL ") + what); bad += 0 if ok else 1
def dies(f):
    try: f(); return False
    except SystemExit as e: return e.code == 2
inf = """[Directories]
1 = system32
2 = Microsoft.NET\\Framework\\v1.0.3705
3 = Microsoft.NET\\Framework\\v2.0.50727
4 = bin\\testdata
[SourceFiles]
fusion.dll = 2
fusion.dll = 1
fusion.dll = 3
shell32.dll = 1
shell32.dll = 4
other.dll = 1
"""
with tempfile.NamedTemporaryFile("w", suffix=".inf", delete=False) as f: f.write(inf); p = f.name
lines = m.parse_reactos_inf(p); os.unlink(p)
check(len(lines) == 6, "every [SourceFiles] line is one entry (%d of 6)" % len(lines))
check([d for n, d in lines if n == "fusion.dll"] == ["Microsoft.NET/Framework/v1.0.3705/fusion.dll", "system32/fusion.dll", "Microsoft.NET/Framework/v2.0.50727/fusion.dll"],
      "a name installed in three directories keeps its three destinations in file order")
check(m.dir_allowed("system32/fusion.dll", tab) and m.dir_allowed("Microsoft.NET/Framework/v1.0.3705/fusion.dll", tab) and m.dir_allowed("Microsoft.NET/Framework/v1.1.4322/fusion.dll", tab)
      and m.dir_allowed("system32/spool/prtprocs/w32x86/winprint.dll", tab), "the table accepts the directories of a full release (the three rows added with this check)")
check(not m.dir_allowed("Microsoft.NET/Framework/v1.0.1234/fusion.dll", tab) and not m.dir_allowed("system32/config/SYSTEM", tab) and not m.dir_allowed("unlisted/x.dll", tab),
      "the table refuses what the engine refuses")
check(dies(lambda: m.self_check({"system32/a.dll": 1, "System32/A.DLL": 2}, tab)), "two destinations that differ only in case collapse: the build fails")
check(dies(lambda: m.self_check({"system32/a.dll": 1, "unlisted/b.dll": 2}, tab)), "a destination in no directory of the table: the build fails")
check(not dies(lambda: m.self_check({"system32/a.dll": 1, "system32/fusion.dll": 2, "Microsoft.NET/Framework/v1.0.3705/fusion.dll": 3}, tab)), "a good release passes")
sys.exit(1 if bad else 0)
