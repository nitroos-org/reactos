#!/bin/bash
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
# final3g-b.sh -- the rows of the lab run for what the run of final3g.sh does not cover: a full system volume during an apply, a mirror that
# answers with a wrong signature, jumps of the system clock, two mirrors, a root rotation over a mirror and an https mirror with a certificate of the lab's
# own CA. Needs what final3g.sh needs, the second lab mirror (port 8100, ctl2.json), the root chains of pub3d.sh rot, and the roots made by keys3g-b.sh
# (extra/rootfo.json: two mirrors; extra/roottls.json: https). ONLY="df1|ws.*" selects rows (a regular expression matched against the whole row name).
LABROOT=${LABROOT:?directory of the lab box}; LAB=$LABROOT/${LABDIR:-lab3g}; cd $LAB
mkdir -p extra logs
B() { printf '%s\n' "$@"; }
CA='CTL {"channel":"A"}'; CB='CTL {"channel":"B"}'; CH='CTL {"channel":"H"}'; CR2='CTL {"channel":"R2"}'
run() { if [ -n "${ONLY:-}" ] && ! [[ "$1" =~ ^($ONLY)([a-z]|$) ]]; then echo "(row $1 skipped)"; return 0; fi; bash run3d.sh "$@"; }
rel() { jq -r ".files[]|select(.dest==\"$2\")|.blob_sha256" pub/updates/v1/releases/$1/release.json; }
echo "######## R11C a repair while an update is unfinished asks no mirror (the program is ended inside the apply, record 3): the boot makes 5 requests for the download, 1 for the blob, 5 for the apply and none for the repair"
run r11c \
 "$(B "$CB" 'G download test' 'G -c jrn:3 -k apply test' 'G repair test' 'G show')"
# ---------------------------------------------------------------- disk full
echo "######## DF1 the system volume is full while the blobs are fetched (release H: six files changed)"
run df1 \
 "$(B "$CA" 'G apply test')" \
 "$(B "$CH" 'G free' 'G fill 100' 'G check test' 'G download test' 'G show' 'G unfill' 'G show' 'G download test' 'G apply test' 'G show' 'G verify')"
echo "######## DF2 full before the apply, blobs already in the cache: the staging of the six files does not fit"
run df2 \
 "$(B "$CA" 'G apply test')" \
 "$(B "$CH" 'G download test' 'G fill 300' 'G apply test' 'G show' 'G verify' 'G unfill' 'G show' 'G apply test' 'G show' 'G verify')"
for n in 1 2 3 4 5; do
echo "######## DF3 the volume is filled at journal record $n of the apply (4 KB left; the room kept for the ending record is already there), then freed in the same boot: the update is undone and the journal ends with ABORT"
run df3n$n \
 "$(B "$CA" 'G apply test')" \
 "$(B "$CH" 'G download test' "G -c jrn:$n -A fill:4 apply test" 'G show' 'G verify' 'G unfill' 'G show' 'G verify' 'G check test' 'G apply test' 'G show' 'G verify')"
done
for n in 2 4; do
echo "######## DF4 the volume is filled at journal record $n and the machine restarts while it is still full (the boot step runs on a full volume), then it is freed"
run df4n$n \
 "$(B "$CA" 'G apply test')" \
 "$(B "$CH" 'G download test' "G -c jrn:$n -A fill:4 apply test" 'G show')" \
 "$(B "$CH" 'G show' 'G verify' 'G free' 'G unfill' 'G show' 'G verify' 'G check test' 'G apply test' 'G show' 'G verify')"
done
for n in 4 5; do
echo "######## DF5 the volume is filled to the last byte at journal record $n of the apply and the machine restarts while it is full (the boot step runs on a full volume); the answers of boot 2 are also read from the second serial port"
SERIAL_LINES=1 run df5n$n \
 "$(B "$CA" 'G apply test')" \
 "$(B "$CH" 'G download test' "G -c jrn:$n -A fill:0 apply test" 'G show')" \
 "$(B "$CH" 'G unfill' 'G show' 'G verify' 'G check test' 'G apply test' 'G show' 'G verify')"
done
# ---------------------------------------------------------------- wrong signature
echo "######## WS1 channel signature changed, then the release signature changed (the mirror goes bad between two commands of one run, boots here are the gaps)"
run ws1 \
 "$(B "$CB" 'G check test' 'G download test' 'G show')" \
 "$(B 'CTL {"channel":"B","badsig_after":0,"badsig_only":["test.json.sig"]}' 'G check test' 'G download test' 'G apply test' 'G show')" \
 "$(B 'CTL {"channel":"B","badsig_after":0,"badsig_only":["release.json.sig"]}' 'G check test' 'G download test' 'G apply test' 'G show')" \
 "$(B "$CB" 'G check test' 'G apply test' 'G show' 'G verify')"
echo "######## WS2 the signature goes bad after N requests of the run (a check is 5 requests: root chain probe, channel, its signature, release, its signature): N = 1, 2, 3, 4 inside the first fetch, N = 5 between the check and the apply of one boot"
for n in 1 2 3 4 5; do
run ws2n$n \
 "$(B "CTL {\"channel\":\"B\",\"badsig_after\":$n}" 'G check test' 'G apply test' 'G show')" \
 "$(B "$CB" 'G check test' 'G apply test' 'G show' 'G verify')"
done
echo "######## WS3 the signature of a blob-carrying release goes bad after the download: apply from the cache"
run ws3 \
 "$(B "$CB" 'G download test' 'G show')" \
 "$(B 'CTL {"channel":"B","badsig_after":0}' 'G apply test' 'G show' 'G verify')" \
 "$(B "$CB" 'G apply test' 'G show' 'G verify')"
# ---------------------------------------------------------------- clock
echo "######## CK1 the clock jumps forward across the expiry of the channel (14 days) and back"
run ck1 \
 "$(B "$CB" 'G check test' 'G clock 1296000' 'G check test' 'G download test' 'G apply test' 'G show' 'G clock -1296000' 'G check test' 'G apply test' 'G show' 'G verify')"
echo "######## CK2 the clock jumps forward across the expiry of the root (12 months) and back"
run ck2 \
 "$(B "$CB" 'G check test' 'G clock 33000000' 'G check test' 'G apply test' 'G verify' 'G show' 'G clock -33000000' 'G check test')"
echo "######## CK3 the clock goes back before the time the channel was signed (one day, one year)"
run ck3 \
 "$(B "$CB" 'G check test' 'G clock -86400' 'G check test' 'G clock -31536000' 'G check test' 'G apply test' 'G show' 'G clock 31622400' 'G check test' 'G apply test' 'G show' 'G verify')"
echo "######## CK4 the clock jumps forward across the expiry in the middle of an apply (record 3) and in the middle of a download"
run ck4a \
 "$(B "$CB" 'G download test' 'G -c jrn:3 -A jump:1296000 apply test' 'G show' 'G verify' 'G check test' 'G clock -1296000' 'G check test')"
run ck4b \
 "$(B 'CTL {"channel":"H","trickle":20000}' 'G -c cache:2 -A jump:1296000 download test' 'G show' 'G check test' 'G clock -1296000' 'G download test' 'G apply test' 'G show' 'G verify')"
echo "######## CK5 the clock jumps back in the middle of an apply, to a time before the channel was signed"
run ck5 \
 "$(B "$CB" 'G download test' 'G -c jrn:3 -A jump:-31536000 apply test' 'G show' 'G verify' 'G clock 31536000' 'G check test')"
# ---------------------------------------------------------------- two mirrors (the driver is given extra/rootfo.json: mirror 0 = port 8099, mirror 1 = port 8100)
export ROOTNAME=rootfo.json
BL=$(rel 2 readme.txt),$(rel 2 system32/drivers/etc/hosts); BLQ=$(printf '"%s",' $(echo $BL | tr , ' ')); BLQ=${BLQ%,}
echo "######## FO1 mirror 0 is down (connections dropped)"
run fo1 \
 "$(B 'CTL {"away_after":0}' 'CTL2 {"channel":"B"}' 'G check test' 'G download test' 'G apply test' 'G show' 'G verify')"
echo "######## FO2 mirror 0 answers every request with 503"
run fo2 \
 "$(B 'CTL {"status":503}' 'CTL2 {"channel":"B"}' 'G check test' 'G download test' 'G apply test' 'G show' 'G verify')"
echo "######## FO3 mirror 0 has good metadata and corrupt blobs (hash mismatch), mirror 1 good"
run fo3 \
 "$(B "CTL {\"channel\":\"B\",\"corrupt\":[$BLQ]}" 'CTL2 {"channel":"B"}' 'G check test' 'G download test' 'G apply test' 'G show' 'G verify')"
echo "######## FO4 mirror 0 serves a wrong signature on the channel, mirror 1 good"
run fo4 \
 "$(B 'CTL {"channel":"B","badsig_after":0,"badsig_only":["test.json.sig"]}' 'CTL2 {"channel":"B"}' 'G check test' 'G apply test' 'G show' 'G verify')"
echo "######## FO5 mirror 0 is stale (channel seq below the state), mirror 1 current"
run fo5 \
 "$(B 'CTL {"channel":"B"}' 'CTL2 {"channel":"B"}' 'G apply test' 'G show')" \
 "$(B 'CTL {"channel":"A"}' 'CTL2 {"channel":"B"}' 'G check test' 'G apply test' 'G show')" \
 "$(B 'CTL {"channel":"stale"}' 'CTL2 {"channel":"B"}' 'G check test' 'G show')"
echo "######## FO6 mirror 0 goes away after the first blob of a six-blob download; mirror 1 finishes it"
run fo6 \
 "$(B "$CA" 'CTL2 {"channel":"H"}' 'G apply test')" \
 "$(B 'CTL {"channel":"H","away_after":1}' 'CTL2 {"channel":"H"}' 'G check test' 'G download test' 'G apply test' 'G show' 'G verify')"
echo "######## FO7 both mirrors bad: wrong signature on one, 503 on the other"
run fo7 \
 "$(B 'CTL {"channel":"B","badsig_after":0}' 'CTL2 {"status":503}' 'G check test' 'G download test' 'G apply test' 'G show' 'G verify')" \
 "$(B "$CB" 'CTL2 {"status":503}' 'G check test' 'G apply test' 'G show' 'G verify')"
echo "######## FO8 mirror 1 only is good for the metadata, mirror 0 corrupts a blob, mirror 1 corrupts a different blob: the blob that no mirror has right"
run fo8 \
 "$(B "CTL {\"channel\":\"B\",\"corrupt\":[\"$(rel 2 readme.txt)\"]}" "CTL2 {\"channel\":\"B\",\"corrupt\":[\"$(rel 2 readme.txt)\"]}" 'G check test' 'G download test' 'G apply test' 'G show' 'G verify')"
unset ROOTNAME
# ---------------------------------------------------------------- root rotation over a mirror
echo "######## RR1 a channel signed by the second release key before the root is rotated: refused"
run rr1 \
 "$(B "$CR2" 'G check test' 'G apply test' 'G show')"
echo "######## RR2 the root chain (version 2, second release key) is on the mirror: the engine rotates, then the chain is gone and the rotation holds"
run rr2 \
 "$(B 'CTL {"channel":"R2","rootdir":"good"}' 'G check test' 'G apply test' 'G show' 'G verify')" \
 "$(B "$CR2" 'G check test' 'G show')" \
 "$(B "$CB" 'G check test' 'G show')" \
 "$(B 'CTL {"channel":"R2","rootdir":"good"}' 'G check test' 'G show')"
echo "######## RR7 the chain is on the mirror and the channel is signed by the old release key only (B): the old key is no longer a release key"
run rr7 \
 "$(B 'CTL {"channel":"B","rootdir":"good"}' 'G check test' 'G apply test' 'G show')"
echo "######## RR3 a root chain signed by a key that is not a root key (evil): refused, nothing rotates"
run rr3 \
 "$(B 'CTL {"channel":"R2","rootdir":"evil"}' 'G check test' 'G show')" \
 "$(B 'CTL {"channel":"B","rootdir":"evil"}' 'G check test' 'G apply test' 'G show')" \
 "$(B "$CB" 'G check test' 'G show')"
echo "######## RR4 a chain with version 3 only (version 2 missing): the chain stops at the pinned root, nothing rotates"
run rr4 \
 "$(B 'CTL {"channel":"R2","rootdir":"skip"}' 'G check test' 'G show')" \
 "$(B 'CTL {"channel":"B","rootdir":"skip"}' 'G check test' 'G show')"
echo "######## RR5 two rotations (2, then 3 which names the first release key again): R2 channel refused, B accepted"
run rr5 \
 "$(B 'CTL {"channel":"R2","rootdir":"chain3"}' 'G check test' 'G show')" \
 "$(B 'CTL {"channel":"B","rootdir":"chain3"}' 'G check test' 'G apply test' 'G show' 'G verify')" \
 "$(B "$CB" 'G check test' 'G show')"
echo "######## RR6 the rotation is held when the root is installed with the old release key later: after RR2 the mirror serves root version 3 only, channel B"
run rr6 \
 "$(B 'CTL {"channel":"R2","rootdir":"good"}' 'G check test' 'G show')" \
 "$(B 'CTL {"channel":"B","rootdir":"skip"}' 'G check test' 'G show')"
echo "######## RR8 the persisted root chain: the chain is on the mirror once (the engine keeps it), then the mirror stops serving it: the walk uses the kept chain from the pinned root, and the old release key stays refused"
run rr8 \
 "$(B 'CTL {"channel":"R2","rootdir":"good"}' 'G check test' 'G apply test' 'G show')" \
 "$(B "$CR2" 'G check test' 'G show')" \
 "$(B "$CB" 'G check test' 'G show')" \
 "$(B 'CTL {"channel":"R2","rootdir":"good"}' 'G check test' 'G show')"
echo "######## RR9 the kept chain is damaged (a signature that parses and does not verify): it is ignored and said, the floor refuses the walk without it, and the next walk that the mirror can serve writes it again"
run rr9 \
 "$(B 'CTL {"channel":"R2","rootdir":"good"}' 'G check test' 'G show')" \
 "$(B "$CR2" 'X copy /y C:\harness\w\rootchain-tampered.json %SystemRoot%\system32\nitro\rootchain.json' 'G show' 'G check test' 'G show')" \
 "$(B 'CTL {"channel":"R2","rootdir":"good"}' 'G check test' 'G show')"
echo "######## RR10 the kept chain is not a chain (garbage): ignored and said, refused by the floor; and the same with the file deleted"
run rr10 \
 "$(B 'CTL {"channel":"R2","rootdir":"good"}' 'G check test' 'G show')" \
 "$(B "$CR2" 'X copy /y C:\harness\w\rootchain-garbage.json %SystemRoot%\system32\nitro\rootchain.json' 'G check test' 'X del %SystemRoot%\system32\nitro\rootchain.json' 'G check test' 'G show')"
echo "######## RR11 the kept chain is older than the floor: two rotations are on the mirror (versions 2 and 3, floor 3), the kept file is replaced by the chain of version 2 alone, and the mirror stops serving the chain: refused (ROOT_ROLLBACK); the mirror that serves the chain again repairs the file"
run rr11 \
 "$(B 'CTL {"channel":"B","rootdir":"chain3"}' 'G check test' 'G show')" \
 "$(B "$CB" 'X copy /y C:\harness\w\rootchain-good.json %SystemRoot%\system32\nitro\rootchain.json' 'G check test' 'G show')" \
 "$(B 'CTL {"channel":"B","rootdir":"chain3"}' 'G check test' 'G show')"
echo "######## RR12 a build with no pinned root finds a kept chain: it says that the file is ignored, refuses, and leaves the file as it was"
run rr12 \
 "$(B 'CTL {"channel":"R2","rootdir":"good"}' 'G check test' 'G show' 'GN check test' 'G show')"
# ---------------------------------------------------------------- https with the lab's CA
export WITHCA=1   # the CA certificate is in the payload of the https rows only (TLS1 does not get it)
echo "######## TLS1 https mirror (port 8443), the lab CA is not in the guest's trust store: no connection is made"
WITHCA= ROOTNAME=roottls.json run tls1 \
 "$(B "$CB" 'G check test' 'G show')"
echo "######## TLS2 the same with the lab CA in the guest's Root store: check, download, apply over https"
ROOTNAME=roottls.json run tls2 \
 "$(B 'X certutil -addstore Root C:\harness\w\labca.crt' "$CB" 'G check test' 'G download test' 'G apply test' 'G show' 'G verify')"
echo "######## TLS3 the mirror address (port 8444) has a certificate of the lab CA for another address (10.77.0.9), the CA is trusted"
ROOTNAME=roottlsbad.json run tls3 \
 "$(B 'X certutil -addstore Root C:\harness\w\labca.crt' "$CB" 'G check test' 'G show')"
echo "######## TLS4 the certificate has expired (clock 40 days ahead, the certificate lives 30 days), CA trusted"
ROOTNAME=roottls.json run tls4 \
 "$(B 'X certutil -addstore Root C:\harness\w\labca.crt' "$CB" 'G check test' 'G clock 3456000' 'G check test' 'G clock -3456000' 'G check test')"
echo "######## TLS5 the pinned root names an https mirror, the driver is given a plain http mirror root without the test field: refused as INSECURE_URL"
ROOTNAME=rootplain.json run tls5 \
 "$(B "$CB" 'G check test')"
echo "ALL-DONE"
