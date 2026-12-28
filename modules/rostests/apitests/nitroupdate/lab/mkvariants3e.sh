#!/bin/bash
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
: ${LABROOT:?directory of the lab box}; export LABROOT
# mkvariants3e.sh -- from the trees of release A (the files of the installed image) and release B (the second real build) make the trees of the
# releases the rows of the run publish:
#   treeC  B and system32/kdcom.dll with one trailing byte (a boot-critical file changed: refused as a whole)
#   treeD  A without system32/xcopy.exe                       (a release that only removes a file)
#   treeE  B without system32/xcopy.exe                       (removes one file and changes two)
#   treeF  A and a new file system32/labadd.txt               (a release that adds a file)
#   treeG  A with readme.txt named ReadMe.txt                 (a release name with upper case)
#   treeH  A with six files changed                           (a multi-file apply)
set -euo pipefail
cd $LABROOT/${LABDIR:-lab3d}
fresh() { rm -rf "$2" "$2.src"; cp -a "$1" "$2"; }
fresh treeB treeC; printf '\x00' >> treeC/system32/kdcom.dll
fresh treeA treeD; rm treeD/system32/xcopy.exe
fresh treeB treeE; rm treeE/system32/xcopy.exe
fresh treeA treeF; printf 'a file that release F adds\r\n' > treeF/system32/labadd.txt
fresh treeA treeG; mv treeG/readme.txt treeG/ReadMe.txt
fresh treeA treeH
for f in readme.txt system32/drivers/etc/quotes system32/drivers/etc/protocol system32/llvm-licenses.txt system32/mesa3d-licenses.txt system32/vulkan-loader-licenses.txt; do
  printf '\r\nrelease H line\r\n' >> treeH/$f
done
for t in B C D E F G H; do echo "tree $t against A:"; { diff -rq treeA tree$t || true; } | sed "s/^/   /"; done
