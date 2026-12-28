#!/bin/bash
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
# mutbuild3f.sh -- three deliberately broken builds, as drivers (lab3f/mut/m1.exe m2.exe m3.exe), to see that the rows fail on them:
#   m1  a replace of a file that is held open without delete sharing is an error again (the probe's sharing violation is not "in use")
#   m2  verify and repair do not refuse while an update is unfinished
#   m3  check and download do not say a hold, and apply refuses it only after the blobs are fetched
# Needs LABROOT, SRC, VARIANT, BUILDX as prep3f.sh. The source files are restored after each build.
: ${LABROOT:?}; : ${SRC:?}; : ${VARIANT:?}; : ${BUILDX:?}
F=$SRC/base/system/nitro-update/nu_cmd.c; FW=$SRC/base/system/nitro-update/nu_fs_win32.c; LAB=$LABROOT/${LABDIR:-lab3f}; mkdir -p $LAB/mut
bd=$SRC/output-$VARIANT-amd64-Release-0x601
build() { (cd /root/ros/hdev && . ./env.sh && export OUT=$LABROOT/out && SRC=$SRC VARIANT=$VARIANT CMAKE_EXTRA="$BUILDX" JOBS=16 bash build.sh amd64 Release 0x601 nitroupdate_mirror 2>&1 | tail -1); cp $bd/modules/rostests/apitests/nitroupdate/nitroupdate_mirror.exe $LAB/mut/$1.exe; (cd $SRC && git checkout base/system/nitro-update/nu_cmd.c base/system/nitro-update/nu_fs_win32.c); }
cd $SRC
sed -i 's/int busy = NT_SUCCESS(ps) || ps == STATUS_SHARING_VIOLATION;/int busy = NT_SUCCESS(ps);/' $FW; git diff --stat | tail -1; build m1
sed -i 's/rc = refuse_unfinished(&s, &ec);/rc = 0;/' $F; git diff --stat | tail -1; build m2
sed -i 's/        say_hold(&s);/        ;/; s/        if (!rc \&\& held)/        if (0)/' $F; git diff --stat | tail -1; build m3
# the driver of the real build again
(cd /root/ros/hdev && . ./env.sh && export OUT=$LABROOT/out && SRC=$SRC VARIANT=$VARIANT CMAKE_EXTRA="$BUILDX" JOBS=16 bash build.sh amd64 Release 0x601 nitroupdate_mirror 2>&1 | tail -1)
ls -la $LAB/mut
