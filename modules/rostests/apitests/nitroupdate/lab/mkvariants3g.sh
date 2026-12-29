#!/bin/bash
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
: ${LABROOT:?directory of the lab box}; export LABROOT
# mkvariants3g.sh -- from the trees of release A (the files of the installed image) and release B (the second real build) make the trees of the
# releases the rows of the run publish:
#   treeC  B and system32/kdcom.dll with one trailing byte (a boot-critical file changed: refused as a whole)
#   treeD  A without system32/xcopy.exe                       (a release that only removes a file)
#   treeE  B without system32/xcopy.exe                       (removes one file and changes two)
#   treeF  A and a new file system32/labadd.txt               (a release that adds a file)
#   treeG  A with readme.txt named ReadMe.txt                 (a release name with upper case)
#   treeH  A with six files changed                           (a multi-file apply)
#   treeI  A with one font file changed                       (a font that win32k has loaded is held open without delete sharing)
#   treeK  A with two files of one name changed, one in each of two directories (fusion.dll in system32 and under Microsoft.NET)
#   treeL  A with the print processor winprint.dll changed    (system32/spool/prtprocs/<arch>/: the directory the i386 image has as w32x86)
set -euo pipefail
cd $LABROOT/${LABDIR:-lab3g}
fresh() { rm -rf "$2" "$2.src"; cp -a "$1" "$2"; }
fresh treeB treeC; printf '\x00' >> treeC/system32/kdcom.dll
fresh treeA treeD; rm treeD/system32/xcopy.exe
fresh treeB treeE; rm treeE/system32/xcopy.exe
fresh treeA treeF; printf 'a file that release F adds\r\n' > treeF/system32/labadd.txt
fresh treeA treeG; mv treeG/readme.txt treeG/ReadMe.txt
fresh treeA treeH
# HFILES: the six files of release H (they have to exist in release A: the default list is the amd64 image's, the i386 image has no llvm and vulkan licence files)
for f in ${HFILES:-readme.txt system32/drivers/etc/quotes system32/drivers/etc/protocol system32/llvm-licenses.txt system32/mesa3d-licenses.txt system32/vulkan-loader-licenses.txt}; do
  printf '\r\nrelease H line\r\n' >> treeH/$f
done
fresh treeA treeI
FONT=${FONT:-Fonts/micross.ttf}; printf 'x' >> treeI/$FONT; echo "font changed in release I: $FONT" > $LABROOT/${LABDIR:-lab3g}/logs/font.txt
fresh treeA treeK
for f in system32/fusion.dll $(cd treeA && ls Microsoft.NET/Framework/*/fusion.dll 2>/dev/null | head -1); do printf 'release K line' >> treeK/$f; echo "release K changes $f"; done
fresh treeA treeL
WP=$(cd treeA && ls system32/spool/prtprocs/*/winprint.dll | head -1); printf 'x' >> treeL/$WP; echo "release L changes $WP"
for t in B C D E F G H I K L; do echo "tree $t against A:"; { diff -rq treeA tree$t || true; } | sed "s/^/   /"; done
