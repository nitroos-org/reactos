#!/bin/bash
: ${LABROOT:?directory of the lab box (holds out/, lab/, keys-throwaway/, tooling-update/)}; export LABROOT
# pub3d.sh rel A|B BDIR BUILDID  -- publish the release of a build dir (seq 1 for A, 2 for B) and sign it with the THROWAWAY release key
# pub3d.sh chans                 -- the channel variants (all signed with the throwaway release key): A B stale oldrel
# Everything lands under $LAB/pub/updates/v1 (docroot of the lab mirror) and $LAB/pub/channels-<variant>/ . Nothing is uploaded anywhere.
set -euo pipefail
K=$LABROOT; LAB=$LABROOT/lab; KD=$K/keys-throwaway; T=$K/tooling-update
PUB=$T/publish/nitro-publish; KC=$T/nitro-keyctl/nitro-keyctl
V=$LAB/pub/updates/v1
now=$(date -u +%FT%TZ); exp=$(date -u -d "+14 days" +%FT%TZ)
case ${1:?} in
  rel)
    side=$2; bdir=$3; bid=$4; seq=1; [ $side = B ] && seq=2
    $PUB build --from-bdir "$bdir" --out $LAB/pub --seq $seq --os-version "2026.12-lab3d$side" --build-id "$bid" --released "$now"
    $KC sign $V/releases/$seq/release.json --key $KD/relR.key.pem >/dev/null
    ls -la $V/releases/$seq/ ;;
  chans)
    mk() { # NAME SEQ RELSEQ SIGNED EXPIRES
      d=$LAB/pub/channels-$1; mkdir -p $d; rm -f $d/test.json $d/test.json.sig
      $KC channel-new $d/test.json --channel test --seq $2 --release $V/releases/$3/release.json --url releases/$3/release.json --signed-at $4 --expires $5 >/dev/null
      $KC sign $d/test.json --key $KD/relR.key.pem >/dev/null; }
    mk A 1 1 $now $exp
    mk B 2 2 $now $exp
    mk stale 3 2 2026-12-10T10:00:00Z 2026-12-20T10:00:00Z
    mk oldrel 3 1 $now $exp
    ls -R $LAB/pub/channels-* ;;
esac
