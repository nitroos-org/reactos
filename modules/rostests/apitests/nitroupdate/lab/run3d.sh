#!/bin/bash
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
: ${LABROOT:?directory of the lab box (holds out/, lab/, keys-throwaway/, tooling-update/)}; export LABROOT
# run3d.sh NAME BOOT1 [BOOT2 ...]  -- boots a throwaway copy of the golden image (GOLDEN, default the lab image A) one time per BOOT argument, on the lab bridge.
# A BOOT is text with one directive per line:
#   CTL {json}      host side, before the boot: the mirror's behaviour file (see mirror3d.py)
#   CUT             the boot ends at the first "NUCUT-STALLED" mark of the driver on COM2: the virtual machine is then ended by its own QMP quit, which is the
#                   power cut (no shutdown, no flush). Without CUT the boot ends when the guest shuts itself down.
#   G <args>        guest: one run of the driver (nitroupdate_mirror.exe with the lab root and the test key ids) with these arguments, output kept
#   X <cmdline>     guest: any command line, output kept
#   PRE <cmdline>   guest: run first, output not kept (the lab's own set-up of a row, e.g. the staging of a file edit)
#   DUMP <paths>    host, right after a CUT: for each path (relative to the system root) the file as the disk holds it after the power cut is hashed and
#                   called OLD or NEW when it equals the file of tree OLDTREE or NEWTREE (directories of the lab: treeA ...), else OTHER or ABSENT
#   CTL2 {json}     the same for the second lab mirror (port 8100)
# ROOTNAME=FILE (a file of $LAB/extra, or root1.json) is the root the driver is given; the installed program always uses the root of the image.
# SERIAL_LINES=1 also prints the driver's lines as they went to the second serial port (for rows in which the system volume is full and a file cannot be written)
#   GN <args>       guest: the same driver with no root file at all (a build without a pinned root)
# WITHCA=1 puts the lab CA certificate (labca.crt) into the payload of the row: only the https rows that trust it use it.
# ROOTNAME as below. MUTEXE=FILE runs the rows with another build of the driver (a deliberately broken engine, to see that the row fails).
# Output: each boot's text and the mirror log are printed at the end. The disk is deleted unless KEEP_DISK=1.
cd /root/ros/hdev; export OUT=$LABROOT/out; . ./env.sh; . ./fsio.sh; export OUT=$LABROOT/out
export VMSLOT_OWNER=${VMSLOT_OWNER:-lab} SERIAL2=1 NETPF=0
K=$LABROOT; LAB=$LABROOT/${LABDIR:-lab3g}
T=${TREE:?the build tree}; ARCH=${ARCH:-amd64}; CFG=${CFG:-Release}; d=output-${VARIANT:-wow64n3e}-$ARCH-$CFG-0x601
golden=${GOLDEN:-${LABGOLDEN:-lab-image-A}}; ip=${LABIP:-90}
name=$1; shift; nb=$#
P=$LAB/payload-$name; rm -rf $P; mkdir -p $P/w
cp ${MUTEXE:-$T/$d/modules/rostests/apitests/nitroupdate/nitroupdate_mirror.exe} $P/w/nitroupdate_mirror.exe 2>/dev/null || cp ${DRIVER:?driver exe not found} $P/w/nitroupdate_mirror.exe
cp $LAB/extra/* $P/w/ 2>/dev/null; [ -n "${WITHCA:-}" ] || rm -f $P/w/labca.crt; cp $LAB/root1.json $P/w/root1.json; cp $LAB/ids.txt $P/w/ids.txt
D0="C:\\harness\\w\\nitroupdate_mirror.exe"; D="$D0 -r C:\\harness\\w\\${ROOTNAME:-root1.json} -i C:\\harness\\w\\ids.txt"
{
  echo '@echo off'
  echo 'mkdir C:\harness\out 2>nul'
  for ((k=nb; k>=2; k--)); do echo "if exist C:\\harness\\out\\boot$((k-1)).done goto b$k"; done
  echo 'goto b1'
  k=0
  for b in "$@"; do
    k=$((k+1)); echo ":b$k"; echo "echo $k > C:\\harness\\out\\boot$k.done"
    echo 'set /a tries=0'; echo ":w$k"
    echo 'ping -n 1 -w 1000 10.77.0.1 | find "TTL=" > nul'; echo "if not errorlevel 1 goto up$k"
    echo 'set /a tries=%tries%+1'; echo "if %tries% LSS 90 goto w$k"; echo ":up$k"
    echo "echo network wait done after %tries% tries >> C:\\harness\\out\\t$k.txt"
    while IFS= read -r line; do
      case "$line" in
        GN\ *) echo "echo ### driver without a root: ${line#GN } >> C:\\harness\\out\\t$k.txt"; echo "$D0 -i C:\\harness\\w\\ids.txt ${line#GN } >> C:\\harness\\out\\t$k.txt 2>&1";;
        G\ *) echo "echo ### driver ${line#G } >> C:\\harness\\out\\t$k.txt"; echo "$D ${line#G } >> C:\\harness\\out\\t$k.txt 2>&1";;
        X\ *) echo "echo ### ${line#X } >> C:\\harness\\out\\t$k.txt"; echo "${line#X } >> C:\\harness\\out\\t$k.txt 2>&1";;
        PRE\ *) echo "${line#PRE } > nul 2>&1";;
      esac
    done <<< "$b"
    echo 'goto end'
  done
  echo ':end'
  echo 'dbgprint ROSHARNESS:TESTS-DONE'
  echo 'echo ROSHARNESS:TESTS-DONE>COM2 2>nul'
  echo 'shutdown -s -f -t 0'
} | sed 's/$/\r/' > $P/payload.cmd
disk=$OUT/disks/$name.raw
PAYLOAD=$P "$H/mkdisk.sh" $golden "$disk" >/dev/null 2>&1 || { echo "mkdisk failed"; exit 1; }
k=0
for b in "$@"; do
  k=$((k+1))
  m0=$(wc -l < $LAB/mirror.log 2>/dev/null || echo 0)
  ctl=$(grep '^CTL ' <<< "$b" | head -1 | sed 's/^CTL //'); [ -n "$ctl" ] && echo "$ctl" > $LAB/ctl.json
  ctl2=$(grep '^CTL2 ' <<< "$b" | head -1 | sed 's/^CTL2 //'); [ -n "$ctl2" ] && echo "$ctl2" > $LAB/ctl2.json
  if grep -q '^CUT' <<< "$b"; then
    "$H/vm.sh" $name-$k --arch $ARCH --disk "$disk" --net tap --ip $ip --until NUCUT-STALLED --then quit --timeout ${BOOTTIMEOUT:-420} > $LAB/logs/$name.$k.log 2>&1
    grep -h "NUCUT-STALLED" $OUT/runs/$name-$k/serial2.log | head -1 | sed "s/^/boot $k cut: /"
    dl=$(grep '^DUMP ' <<< "$b" | sed 's/^DUMP //')
    if [ -n "$dl" ]; then
      for p in $dl; do
        h=$(fs_cat "$disk" "ReactOS/$p" 2>/dev/null | sha256sum | cut -c1-64)
        if [ "$h" = e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855 ]; then v=ABSENT
        elif [ -n "${OLDTREE:-}" ] && [ -f "$LAB/$OLDTREE/$p" ] && [ "$h" = "$(sha256sum < $LAB/$OLDTREE/$p | cut -c1-64)" ]; then v=OLD
        elif [ -n "${NEWTREE:-}" ] && [ -f "$LAB/$NEWTREE/$p" ] && [ "$h" = "$(sha256sum < $LAB/$NEWTREE/$p | cut -c1-64)" ]; then v=NEW
        else v=OTHER; fi
        echo "boot $k after the cut: $p is $v"
      done
    fi
  else
    "$H/vm.sh" $name-$k --arch $ARCH --disk "$disk" --net tap --ip $ip --until ROSHARNESS:TESTS-DONE --then wait-exit --timeout ${BOOTTIMEOUT:-420} > $LAB/logs/$name.$k.log 2>&1
    brc=$?; echo "boot $k rc=$brc booted=$(cat $OUT/runs/$name-$k/booted_secs 2>/dev/null)"
    if [ $brc != 0 ]; then echo "boot $k: TIMED OUT or failed; the last step it started: $(fs_cat "$disk" harness/out/t$k.txt 2>/dev/null | tr -d '\r' | grep -a '^###' | tail -n 1)"; fi
  fi
  echo "boot $k mirror requests: $(( $(wc -l < $LAB/mirror.log 2>/dev/null || echo 0) - m0 ))"
done
k=0
for b in "$@"; do k=$((k+1)); echo "===== boot $k"; fs_cat "$disk" harness/out/t$k.txt 2>/dev/null | tr -d '\r' || echo "(no output file)"
  if [ -n "${SERIAL_LINES:-}" ]; then echo "----- boot $k, the driver's lines on the second serial port"; tr -d '\r' < $OUT/runs/$name-$k/serial2.log 2>/dev/null | grep -a "^RUN \|^EXIT \|^NUACT\|^FILL\|^FREE\|^UNFILL\|^CLOCK\|^  \|^NUCUT"; fi
done
echo "===== mirror log (since this run's start)"; tail -n ${MLOGN:-40} $LAB/mirror.log 2>/dev/null
[ "${KEEP_DISK:-0}" = 1 ] || rm -f "$disk" "$disk.swap"
rm -rf $P
