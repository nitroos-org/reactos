#!/bin/bash
: ${LABROOT:?directory of the lab box (holds out/, lab/, keys-throwaway/, tooling-update/)}; export LABROOT
# run3d.sh NAME BOOT1 [BOOT2 ...]  -- boots a throwaway copy of the golden image (GOLDEN, default the lab image A) one time per BOOT argument, on the lab bridge.
# A BOOT is text with one directive per line:
#   CTL {json}      host side, before the boot: the mirror's behaviour file (see mirror3d.py)
#   CUT             the boot ends at the first "NUCUT-STALLED" mark of the driver on COM2: the virtual machine is then ended by its own QMP quit, which is the
#                   power cut (no shutdown, no flush). Without CUT the boot ends when the guest shuts itself down.
#   G <args>        guest: one run of the driver (nitroupdate_mirror.exe with the lab root and the test key ids) with these arguments, output kept
#   X <cmdline>     guest: any command line, output kept
#   PRE <cmdline>   guest: run first, output not kept (the lab's own set-up of a row, e.g. the staging of a file edit)
# Output: each boot's text and the mirror log are printed at the end. The disk is deleted unless KEEP_DISK=1.
cd /root/ros/hdev; export OUT=$LABROOT/out; . ./env.sh; . ./fsio.sh; export OUT=$LABROOT/out
export VMSLOT_OWNER=${VMSLOT_OWNER:-lab} SERIAL2=1 NETPF=0
K=$LABROOT; LAB=$LABROOT/lab
T=${TREE:?the build tree}; d=output-wow64n3d-amd64-Release-0x601
golden=${GOLDEN:-${LABGOLDEN:-lab-image-A}}; ip=${LABIP:-90}
name=$1; shift; nb=$#
P=$LAB/payload-$name; rm -rf $P; mkdir -p $P/w
cp $T/$d/modules/rostests/apitests/nitroupdate/nitroupdate_mirror.exe $P/w/ 2>/dev/null || cp ${DRIVER:?driver exe not found} $P/w/
cp $LAB/extra/* $P/w/ 2>/dev/null; cp $LAB/root1.json $P/w/root1.json; cp $LAB/ids.txt $P/w/ids.txt
D='C:\harness\w\nitroupdate_mirror.exe -r C:\harness\w\root1.json -i C:\harness\w\ids.txt'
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
  ctl=$(grep '^CTL ' <<< "$b" | head -1 | sed 's/^CTL //'); [ -n "$ctl" ] && echo "$ctl" > $LAB/ctl.json
  if grep -q '^CUT' <<< "$b"; then
    "$H/vm.sh" $name-$k --arch amd64 --disk "$disk" --net tap --ip $ip --until NUCUT-STALLED --then quit --timeout ${BOOTTIMEOUT:-420} > $LAB/logs/$name.$k.log 2>&1
    grep -h "NUCUT-STALLED" $OUT/runs/$name-$k/serial2.log | head -1 | sed "s/^/boot $k cut: /"
  else
    "$H/vm.sh" $name-$k --arch amd64 --disk "$disk" --net tap --ip $ip --until ROSHARNESS:TESTS-DONE --then wait-exit --timeout ${BOOTTIMEOUT:-420} > $LAB/logs/$name.$k.log 2>&1
    echo "boot $k rc=$? booted=$(cat $OUT/runs/$name-$k/booted_secs 2>/dev/null)"
  fi
done
k=0
for b in "$@"; do k=$((k+1)); echo "===== boot $k"; fs_cat "$disk" harness/out/t$k.txt 2>/dev/null | tr -d '\r' || echo "(no output file)"; done
echo "===== mirror log (since this run's start)"; tail -n ${MLOGN:-40} $LAB/mirror.log 2>/dev/null
[ "${KEEP_DISK:-0}" = 1 ] || rm -f "$disk" "$disk.swap"
rm -rf $P
