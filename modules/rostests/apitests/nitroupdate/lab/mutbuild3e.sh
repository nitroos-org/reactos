#!/bin/bash
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
# mutbuild3e.sh -- three deliberately broken builds of the command layer, as drivers (lab3d/mut/m1.exe m2.exe m3.exe), to see that the rows fail on them:
#   m1  check and apply decide "nothing to do" from the plan's changed-file count, as before the fix (a release that only drops files is skipped)
#   m2  check and download do not refuse while an update is unfinished, and apply does not settle it first
#   m3  repair compares the release name and the recorded name case-sensitively
# Needs LABROOT, SRC, VARIANT, BUILDX as prep3e.sh. The source file is restored after each build.
: ${LABROOT:?}; : ${SRC:?}; : ${VARIANT:?}; : ${BUILDX:?}
F=$SRC/base/system/nitro-update/nu_cmd.c; LAB=$LABROOT/${LABDIR:-lab3d}; mkdir -p $LAB/mut
bd=$SRC/output-$VARIANT-amd64-Release-0x601
build() { (cd /root/ros/hdev && . ./env.sh && export OUT=$LABROOT/out && SRC=$SRC VARIANT=$VARIANT CMAKE_EXTRA="$BUILDX" JOBS=16 bash build.sh amd64 Release 0x601 nitroupdate_mirror 2>&1 | tail -1); cp $bd/modules/rostests/apitests/nitroupdate/nitroupdate_mirror.exe $LAB/mut/$1.exe; (cd $SRC && git checkout base/system/nitro-update/nu_cmd.c); }
cd $SRC
sed -i 's/if (!rc \&\& s.ol.noop)/if (!rc \&\& !s.plan.nchange)/; s/        if (s.ol.noop)/        if (!s.plan.nchange)/' $F; git diff --stat | tail -1; build m1
sed -i 's/    if (unfinished)$/    if (0 \&\& unfinished)/; s/        rc = settle(\&s, \&ec);/        rc = 0;/' $F; git diff --stat | tail -1; build m2
sed -i 's/!_stricmp(s.ver.release->files\[k\].dest, rep.bad\[i\])/!strcmp(s.ver.release->files[k].dest, rep.bad[i])/' $F; git diff --stat | tail -1; build m3
# the driver of the real build again
(cd /root/ros/hdev && . ./env.sh && export OUT=$LABROOT/out && SRC=$SRC VARIANT=$VARIANT CMAKE_EXTRA="$BUILDX" JOBS=16 bash build.sh amd64 Release 0x601 nitroupdate_mirror 2>&1 | tail -1)
ls -la $LAB/mut
