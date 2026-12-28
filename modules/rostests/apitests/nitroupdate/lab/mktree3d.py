#!/usr/bin/env python3
"""mktree3d.py BDIR GOLDEN.files OUTTREE -- a tree of symlinks to the files a build lists (nitro-publish's mapping of the install media) that the
installed image also has (paths from the golden's file list, case-insensitive). Prints the files the media lists that the image does not have."""
import os, sys, tempfile, shutil
src = open(os.path.join(os.environ["LABROOT"], "tooling-update/publish/nitro-publish")).read().replace("\nmain()\n", "\n")
g = {"__file__": os.path.join(os.environ["LABROOT"], "tooling-update/publish/nitro-publish"), "__name__": "np"}
exec(compile(src, "np", "exec"), g)
bdir, lst, out = sys.argv[1:4]
w = tempfile.mkdtemp()
files = g["collect_from_bdir"](bdir, w)
disk = set()
for l in open(lst):
    if l.startswith("#") or not l.strip(): continue
    p = l.rstrip("\n").split("  ", 1)[1]
    if p.lower().startswith("reactos/"): disk.add(p[8:].lower())
shutil.rmtree(out, ignore_errors=True)
keep = missing = 0
keepdir = os.path.join(os.path.dirname(out), os.path.basename(out) + ".src")
shutil.rmtree(keepdir, ignore_errors=True); os.makedirs(keepdir)
for d, p in sorted(files.items()):
    if d.lower() not in disk:
        missing += 1; print("not on the image:", d); continue
    # copy (the temporary extraction goes away): hard link when possible
    t = os.path.join(out, d); os.makedirs(os.path.dirname(t), exist_ok=True)
    shutil.copyfile(p, t); keep += 1
shutil.rmtree(w, ignore_errors=True)
print("tree: %d files, %d media files not on the image" % (keep, missing))
