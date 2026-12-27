#!/bin/bash
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
: ${LABROOT:?directory of the lab box}; export LABROOT
# prep3g.sh -- after the lab image A was built (golden.sh make, variant VARIANT, tag GOLDEN): the files of the installed image, the second real build B
# (A and two edits in user files, the same build directory), the trees, the signed releases and the channels. Needs: SRC (the source tree of the build),
# VARIANT, GOLDEN, BUILDX (the cmake options of the image build), hdev (build.sh, fsio.sh) under /root/ros/hdev.
: ${SRC:?}; : ${VARIANT:?}; : ${GOLDEN:?}; : ${BUILDX:?}
LABDIR=${LABDIR:-lab3g}; export LABDIR
cd /root/ros/hdev; export OUT=$LABROOT/out; . ./env.sh; . ./fsio.sh; export OUT=$LABROOT/out
ARCH=${ARCH:-amd64}; CFG=${CFG:-Release}
BD=$SRC/output-$VARIANT-$ARCH-$CFG-0x601
disk=$OUT/disks/$GOLDEN.base.raw; fs_mount $disk ro >/dev/null 2>&1
R=$(ls -d $FS_MNT/*[Rr]eact[Oo][Ss] | head -1); (cd "$R" && find . -type f -print0 | xargs -0 sha256sum | sed "s|  \./|  |" > $LABROOT/$LABDIR/diskhash.txt); cd /; fs_umount >/dev/null 2>&1
# the build directory must hold build A (it may hold a build B of an earlier run: the files of its media are the ones a tree is made from)
(cd /root/ros/hdev && SRC=$SRC VARIANT=$VARIANT CMAKE_EXTRA="$BUILDX" JOBS=24 bash build.sh $ARCH $CFG 0x601 bootcdregtest > $LABROOT/$LABDIR/logs/buildA.log 2>&1; echo "build A rc=$?")
# HALSRC (a file of the build directory): the hal the image was installed with, under the name hal.dll (the i386 image has the multiprocessor ACPI hal);
# EXCLUDE (files of the tree, space separated): files built after the image was (the driver) are not part of the release
fixtree() {
    [ -z "${HALSRC:-}" ] || cp $BD/$HALSRC $1/system32/hal.dll
    for x in ${EXCLUDE:-}; do rm -f $1/$x; done
}
cd $LABROOT/$LABDIR; mkdir -p logs; rm -rf pub treeA treeA.src treeB treeB.src; mkdir pub
BID=$(git -C $SRC rev-parse --short=11 HEAD)
python3 mktree3d.py $BD $OUT/golden/$GOLDEN.files treeA | tail -1
fixtree treeA
python3 - <<PY | tee logs/treeA-check.txt
import os,hashlib
d={}
for l in open("diskhash.txt"):
    h,p=l.rstrip("\n").split("  ",1); d[p.lower()]=h
bad=0;n=0
for r,_,fs in os.walk("treeA"):
    for f in fs:
        p=os.path.join(r,f); k=os.path.relpath(p,"treeA").lower(); n+=1
        if hashlib.sha256(open(p,"rb").read()).hexdigest()!=d.get(k): bad+=1; print("DIFF",k)
print("tree A files",n,"differing from the installed disk",bad)
PY
bash pub3d.sh rel A 1 $PWD/treeA $BID > logs/pubA.log 2>&1
# build B: the same build directory, two edited user files (a visible text file and a config-class file), then the edits are taken back
cd $SRC
printf 'Release B of the update lab run: this line is the visible change in a user file.\r\n' >> boot/bootdata/readme.txt
printf '127.0.0.2 lab-release-b\r\n' >> media/drivers/etc/hosts
cd /root/ros/hdev
SRC=$SRC VARIANT=$VARIANT CMAKE_EXTRA="$BUILDX" JOBS=24 bash build.sh $ARCH $CFG 0x601 bootcdregtest > $LABROOT/$LABDIR/logs/buildB.log 2>&1; echo "build B rc=$?"
(cd $SRC && git checkout boot/bootdata/readme.txt media/drivers/etc/hosts)
cd $LABROOT/$LABDIR
python3 mktree3d.py $BD $OUT/golden/$GOLDEN.files treeB | tail -1
fixtree treeB
diff -rq treeA treeB > logs/diffAB.txt; cat logs/diffAB.txt
bash mkvariants3g.sh > logs/variants.txt 2>&1; cat logs/variants.txt
n=1; for t in B C D E F G H I K L; do n=$((n+1)); bash pub3d.sh rel $t $n $PWD/tree$t $BID > logs/pub$t.log 2>&1 || echo "publish $t FAILED"; done
bash pub3d.sh chans > logs/pubchans.log 2>&1
echo prep3g done
