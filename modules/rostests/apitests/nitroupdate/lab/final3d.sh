LABROOT=${LABROOT:?directory of the lab box}; cd $LABROOT/lab
mkdir -p extra logs
printf '@echo off\r\necho tamper>> C:\\ReactOS\\readme.txt\r\ndel C:\\ReactOS\\system32\\xcopy.exe\r\necho 6.6.6.6 locally-edited>> C:\\ReactOS\\system32\\drivers\\etc\\hosts\r\n' > extra/dmg.cmd
printf '@echo off\r\necho local-edit>> C:\\ReactOS\\system32\\drivers\\etc\\quotes\r\n' > extra/dmg2.cmd
printf '@echo off\r\necho 6.6.6.6 locally-edited>> C:\\ReactOS\\system32\\drivers\\etc\\hosts\r\n' > extra/dmg3.cmd
B() { printf '%s\n' "$@"; }
CB='CTL {"channel":"B"}'; CA='CTL {"channel":"A"}'
BLOB=$(grep -o "blobs/sha256/../[0-9a-f]*" mirror.log | head -0)
echo "######## R1 basic path, refusals, repair, rollback (first update of a setup-installed system)"
bash run3d.sh r1 \
 "$(B "$CB" 'G show' 'G check test' 'G download test' 'G show' 'G apply test' 'G show' 'G verify')" \
 "$(B "$CB" 'G show' 'G verify' 'G check test')" \
 "$(B "$CB" 'X call C:\harness\w\dmg.cmd' 'G verify' 'G repair test' 'G verify' 'G show')" \
 "$(B 'CTL {"channel":"oldrel"}' 'G check test' 'G apply test' 'G show')" \
 "$(B "$CA" 'G check test')" \
 "$(B 'CTL {"channel":"stale"}' 'G check test')" \
 "$(B 'CTL {"channel":"C"}' 'G check test' 'G apply test' 'G show')" \
 "$(B "$CB" 'G show' 'G verify')" \
 "$(B "$CB" 'G rollback' 'G show' 'G verify')" \
 "$(B "$CB" 'G show' 'G verify')"
echo "######## R2 record baseline: edited plain file, apply A then B (config delivered), then edited config kept"
bash run3d.sh r2 \
 "$(B "$CA" 'X call C:\harness\w\dmg2.cmd' 'X find "local-edit" C:\ReactOS\system32\drivers\etc\quotes' 'G check test' 'G apply test' 'X find "local-edit" C:\ReactOS\system32\drivers\etc\quotes' 'G show' 'G verify')" \
 "$(B "$CB" 'G check test' 'G apply test' 'G show' 'G verify')"
echo "######## R2b same with the config file edited before B"
bash run3d.sh r2b \
 "$(B "$CA" 'G apply test' 'G show')" \
 "$(B "$CB" 'X call C:\harness\w\dmg3.cmd' 'G check test' 'G apply test' 'G show' 'G verify')"
echo "######## R3a download cut inside the transfer"
bash run3d.sh r3a \
 "$(B 'CTL {"channel":"B","trickle":1000}' CUT 'G -c time:1800 download test')" \
 "$(B "$CB" 'G show' 'G check test' 'G download test' 'G apply test' 'G show' 'G verify')"
echo "######## R3b download cut as the blob lands in the cache"
bash run3d.sh r3b \
 "$(B 'CTL {"channel":"B","trickle":1000}' CUT 'G -c cache:1 download test')" \
 "$(B "$CB" 'G show' 'G apply test' 'G show' 'G verify')"
for spec in "1 0" "2 0" "3 0" "4 0" "4 2" "4 5" "5 0" "6 0"; do
 set -- $spec; n=$1; dl=$2
echo "######## R4 apply cut at journal record $n delay $dl ms"
bash run3d.sh r4n${n}d$dl \
 "$(B "$CB" 'G download test' CUT "G -c jrn:$n -d $dl apply test")" \
 "$(B "$CB" 'G show' 'G verify' 'G check test')" \
 "$(B "$CB" 'G show' 'G verify')"
done
BLOB=$(jq -r '.files[]|select(.dest=="readme.txt")|.blob_sha256' pub/updates/v1/releases/2/release.json)
echo "######## R5 one bad blob ($BLOB)"
bash run3d.sh r5 \
 "$(B "CTL {\"channel\":\"B\",\"corrupt\":[\"$BLOB\"]}" 'G check test' 'G download test' 'G apply test' 'G show' 'G verify')" \
 "$(B "$CB" 'G apply test' 'G show' 'G verify')"
echo "######## R6 the mirror goes away (mirror restarted so that blob counts start at 0)"
kill $(cat mirror.pid); sleep 1
nohup python3 mirror3d.py $PWD/pub $PWD/ctl.json 10.77.0.1 8099 > logs/mirror.out 2>&1 & echo $! > mirror.pid; sleep 1
bash run3d.sh r6 \
 "$(B 'CTL {"channel":"B","half_blob":1}' 'G check test' 'G download test' 'G show' 'G verify')" \
 "$(B 'CTL {"channel":"B","away_after":0}' 'G check test' 'G apply test' 'G show')" \
 "$(B "$CB" 'G apply test' 'G show' 'G verify')"
echo "ALL-DONE"
