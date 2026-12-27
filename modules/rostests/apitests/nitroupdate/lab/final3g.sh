#!/bin/bash
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
# final3g.sh -- every row of the mirror run, in the order of the note. Needs LABROOT, TREE (the source tree of the lab image build), GOLDEN (tag of the lab
# image A), VARIANT (its build variant), and the releases and channels of prep3f.sh. Output on stdout: run it as
#   LABROOT=... TREE=... GOLDEN=... bash final3g.sh > logs/final3g.out 2>&1
LABROOT=${LABROOT:?directory of the lab box}; LAB=$LABROOT/${LABDIR:-lab3g}; cd $LAB
mkdir -p extra logs
printf '@echo off\r\necho tamper>> C:\\ReactOS\\readme.txt\r\ndel C:\\ReactOS\\system32\\xcopy.exe\r\necho 6.6.6.6 locally-edited>> C:\\ReactOS\\system32\\drivers\\etc\\hosts\r\n' > extra/dmg.cmd
printf '@echo off\r\necho local-edit>> C:\\ReactOS\\system32\\drivers\\etc\\quotes\r\n' > extra/dmg2.cmd
printf '@echo off\r\necho 6.6.6.6 locally-edited>> C:\\ReactOS\\system32\\drivers\\etc\\hosts\r\n' > extra/dmg3.cmd
printf '@echo off\r\necho tamper>> C:\\ReactOS\\readme.txt\r\n' > extra/dmg4.cmd
B() { printf '%s\n' "$@"; }
CA='CTL {"channel":"A"}'; CB='CTL {"channel":"B"}'; CC='CTL {"channel":"C"}'; CD='CTL {"channel":"D"}'; CE='CTL {"channel":"E"}'
CF='CTL {"channel":"F"}'; CG='CTL {"channel":"G"}'; CH='CTL {"channel":"H"}'; CI='CTL {"channel":"I"}'; CK='CTL {"channel":"K"}'; CL='CTL {"channel":"L"}'
# ONLY="r11|r12u[0-9]+": run only the rows whose name matches, as an extended regular expression (the others are skipped)
run() { if [ -n "${ONLY:-}" ] && ! [[ "$1" =~ ^($ONLY)([a-z]|$) ]]; then echo "(row $1 skipped)"; return 0; fi; bash run3d.sh "$@"; }
echo "######## R1 basic path, refusals, repair, rollback (first update of a setup-installed system)"
run r1 \
 "$(B "$CB" 'G show' 'G check test' 'G download test' 'G show' 'G apply test' 'G show' 'G verify')" \
 "$(B "$CB" 'G show' 'G verify' 'G check test')" \
 "$(B "$CB" 'X call C:\harness\w\dmg.cmd' 'G verify' 'G repair test' 'G verify' 'G show')" \
 "$(B 'CTL {"channel":"oldrel"}' 'G check test' 'G apply test' 'G show')" \
 "$(B "$CA" 'G check test')" \
 "$(B 'CTL {"channel":"stale"}' 'G check test')" \
 "$(B "$CC" 'G check test' 'G apply test' 'G show')" \
 "$(B "$CB" 'G show' 'G verify')" \
 "$(B "$CB" 'G rollback' 'G show' 'G verify')" \
 "$(B "$CB" 'G show' 'G verify')"
echo "######## R2 record baseline: edited plain file, apply A then B (config delivered)"
run r2 \
 "$(B "$CA" 'X call C:\harness\w\dmg2.cmd' 'X find "local-edit" C:\ReactOS\system32\drivers\etc\quotes' 'G check test' 'G apply test' 'X find "local-edit" C:\ReactOS\system32\drivers\etc\quotes' 'G show' 'G verify')" \
 "$(B "$CB" 'G check test' 'G apply test' 'G show' 'G verify')"
echo "######## R2b release A on a disk that equals A, no record: the record is written"
run r2b \
 "$(B "$CA" 'G show' 'G check test' 'G apply test' 'G show' 'G apply test' 'G check test' 'G verify')"
echo "######## R2c config file edited after the record: kept"
run r2c \
 "$(B "$CA" 'G apply test' 'G show')" \
 "$(B "$CB" 'X call C:\harness\w\dmg3.cmd' 'G check test' 'G apply test' 'G show' 'G verify')"
echo "######## R3a download cut inside the transfer"
run r3a \
 "$(B 'CTL {"channel":"B","trickle":1000}' CUT 'G -c time:1800 download test')" \
 "$(B "$CB" 'G show' 'G check test' 'G download test' 'G apply test' 'G show' 'G verify')"
echo "######## R3b download cut as the blob lands in the cache"
run r3b \
 "$(B 'CTL {"channel":"B","trickle":1000}' CUT 'G -c cache:1 download test')" \
 "$(B "$CB" 'G show' 'G apply test' 'G show' 'G verify')"
for spec in "1 0" "2 0" "3 0" "4 0" "4 2" "4 5" "5 0" "6 0"; do
 set -- $spec; n=$1; dl=$2
echo "######## R4 apply cut at journal record $n delay $dl ms"
run r4n${n}d$dl \
 "$(B "$CB" 'G download test' CUT "G -c jrn:$n -d $dl apply test")" \
 "$(B "$CB" 'G show' 'G verify' 'G check test')" \
 "$(B "$CB" 'G show' 'G verify')"
done
BLOB=$(jq -r '.files[]|select(.dest=="readme.txt")|.blob_sha256' pub/updates/v1/releases/2/release.json)
echo "######## R5 one bad blob ($BLOB)"
run r5 \
 "$(B "CTL {\"channel\":\"B\",\"corrupt\":[\"$BLOB\"]}" 'G check test' 'G download test' 'G apply test' 'G show' 'G verify')" \
 "$(B "$CB" 'G apply test' 'G show' 'G verify')"
echo "######## R6 the mirror goes away (mirror restarted so that blob counts start at 0)"
kill $(cat mirror.pid); sleep 1
nohup python3 mirror3d.py $PWD/pub $PWD/ctl.json 10.77.0.1 8099 > logs/mirror.out 2>&1 & echo $! > mirror.pid; sleep 1
run r6 \
 "$(B 'CTL {"channel":"B","half_blob":1}' 'G check test' 'G download test' 'G show' 'G verify')" \
 "$(B 'CTL {"channel":"B","away_after":0}' 'G check test' 'G apply test' 'G show')" \
 "$(B "$CB" 'G apply test' 'G show' 'G verify')"
echo "######## R7 the installed program refuses http"
run r7 \
 "$(B "$CB" 'X C:\ReactOS\system32\nitro-update.exe check test')"
echo "######## R8a a release that only removes a file (D = A without xcopy.exe)"
run r8a \
 "$(B "$CA" 'G apply test' 'G show' 'G verify')" \
 "$(B "$CD" 'G check test' 'G download test' 'G apply test' 'G show' 'G verify' 'G check test')" \
 "$(B "$CD" 'G show' 'G verify' 'G apply test')"
echo "######## R8b a release that removes a file and changes two (E = B without xcopy.exe)"
run r8b \
 "$(B "$CA" 'G apply test')" \
 "$(B "$CE" 'G check test' 'G download test' 'G apply test' 'G show' 'G verify' 'G check test')"
echo "######## R9 a release that adds a file (F = A and system32/labadd.txt)"
run r9 \
 "$(B "$CA" 'G apply test')" \
 "$(B "$CF" 'G check test' 'G apply test' 'G show' 'X type C:\ReactOS\system32\labadd.txt' 'G verify' 'G rollback' 'X dir /b C:\ReactOS\system32\labadd.txt')" \
 "$(B "$CF" 'X dir /b C:\ReactOS\system32\labadd.txt' 'G verify')"
echo "######## R10 repair of a file whose release name has upper case (G names ReadMe.txt)"
run r10 \
 "$(B "$CG" 'G check test' 'G apply test' 'G show')" \
 "$(B "$CG" 'X call C:\harness\w\dmg4.cmd' 'G verify' 'G repair test' 'G verify' 'G show')"
echo "######## R11 check, download and apply while an update is unfinished (the program is ended inside the apply, record 3)"
run r11 \
 "$(B "$CB" 'G download test' 'G -c jrn:3 -k apply test' 'G show' 'G check test' 'G download test' 'G verify' 'G repair test' 'G apply test' 'G show' 'G verify')"
# R12: the six files of release H (HFILES, as mkvariants3g.sh) and the three that are held; the defaults are the amd64 image's
HF=(${HFILES:-readme.txt system32/drivers/etc/quotes system32/drivers/etc/protocol system32/llvm-licenses.txt system32/mesa3d-licenses.txt system32/vulkan-loader-licenses.txt})
R12MID=${R12MID:-system32\\llvm-licenses.txt}; R12LAST=${R12LAST:-system32\\vulkan-loader-licenses.txt}
CNT='X find /c "release H line"'; for x in "${HF[@]}"; do CNT="$CNT C:\\ReactOS\\${x//\//\\}"; done
for pos in "first readme.txt" "middle $R12MID" "last $R12LAST"; do
 set -- $pos; nm=$1; held=$2
echo "######## R12$nm six files changed, the $nm file of the plan ($held) held open by a program without delete sharing: the other five are replaced, the boot step finishes the held one"
run r12$nm \
 "$(B "$CA" 'G apply test' 'G show')" \
 "$(B "$CH" 'G download test' "G -o $held apply test" 'G show' "$CNT" 'G check test')" \
 "$(B "$CH" 'G show' 'G verify' 'G check test' "$CNT")"
done
echo "######## R15 a release that changes a font that win32k has loaded (I): the replace waits for the boot step"
run r15 \
 "$(B "$CA" 'G apply test' 'G show')" \
 "$(B "$CI" 'G check test' 'G download test' 'G apply test' 'G show' 'G verify')" \
 "$(B "$CI" 'G show' 'G verify' 'G check test' 'G apply test')"
echo "######## R16 a hold: check and download say it, apply refuses before it fetches anything"
run r16 \
 "$(B "$CA" 'G apply test' 'G hold-set' 'G hold-status')" \
 "$(B "$CB" 'G apply test' 'G show' 'G check test' 'G download test' 'G show' 'G hold-clear' 'G hold-status' 'G apply test' 'G show')"
echo "######## R17 a release that changes two files of one name in two directories (K)"
run r17 \
 "$(B "$CA" 'G apply test')" \
 "$(B "$CK" 'G check test' 'G apply test' 'G show' 'G verify' 'X dir C:\ReactOS\system32\fusion.dll' 'X dir /s /b C:\ReactOS\Microsoft.NET\fusion.dll' 'X dir C:\ReactOS\Microsoft.NET\Framework\v2.0.50727\fusion.dll' 'G check test')"
echo "######## R18 a release that changes the print processor winprint.dll (L)"
run r18 \
 "$(B "$CA" 'G apply test')" \
 "$(B "$CL" 'G check test' 'G apply test' 'G show')" \
 "$(B "$CL" 'G show' 'G verify' 'G check test')"
for n in 2 4 6; do
echo "######## R13 repair cut at journal record $n (three files damaged first)"
OLDTREE=treeA NEWTREE=treeB run r13n$n \
 "$(B "$CB" 'G apply test' 'G show')" \
 "$(B "$CB" 'X call C:\harness\w\dmg.cmd' 'G verify' CUT "G -c jrn:$n repair test" 'DUMP readme.txt system32/xcopy.exe')" \
 "$(B "$CB" 'G show' 'G verify' 'G repair test' 'G verify')"
done
for n in 2 3 5; do
echo "######## R14 rollback cut at journal record $n"
OLDTREE=treeA NEWTREE=treeB run r14n$n \
 "$(B "$CB" 'G apply test' 'G show')" \
 "$(B "$CB" CUT "G -c jrn:$n rollback" 'DUMP readme.txt system32/drivers/etc/hosts')" \
 "$(B "$CB" 'G show' 'G verify' 'G rollback' 'G show' 'G verify')"
done
echo "ALL-DONE"
