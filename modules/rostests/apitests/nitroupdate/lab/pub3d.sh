#!/bin/bash
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
: ${LABROOT:?directory of the lab box (holds out/, lab3d/, keys-throwaway/, tooling-update/)}; export LABROOT
# pub3d.sh rel NAME SEQ TREEDIR BUILDID  -- publish the release of a tree of files (seq SEQ) and sign it with the THROWAWAY release key
# pub3d.sh chans                          -- the channel variants, all signed with the throwaway release key:
#                                            channel name -> (channel seq, release seq): A 1 1, B 2 2, C 3 3, stale 5 2 (expired), oldrel 6 1,
#                                            D 10 4, E 11 5, F 12 6, G 13 7, H 14 8, I 15 9, K 16 10, L 17 11
# pub3d.sh rot                            -- root chains for the rotation rows (root-good, root-evil, root-chain3, root-skip under $LAB, served by the mirror's
#                                            rootdir key) and the channels signed by the second release key: R2 30 2 (signed by relR2); the
#                                            signature of release 2 is given a second signature (relR2), so that it holds under the old and the new root
# Everything lands under $LAB/pub/updates/v1 (docroot of the lab mirror) and $LAB/pub/channels-<variant>/ . Nothing is uploaded anywhere.
set -euo pipefail
K=$LABROOT; LAB=$LABROOT/${LABDIR:-lab3d}; KD=$K/keys-throwaway; T=$K/tooling-update
PUB=$T/publish/nitro-publish; DT=${DIRTABLE:?nu_plan.c of the engine the lab image has}; KC=$T/nitro-keyctl/nitro-keyctl
V=$LAB/pub/updates/v1
now=$(date -u +%FT%TZ); exp=$(date -u -d "+14 days" +%FT%TZ)
case ${1:?} in
  rel)
    name=$2; seq=$3; tree=$4; bid=$5
    $PUB build --tree "$tree" --dir-table "$DT" --out $LAB/pub --seq $seq --os-version "2026.12-lab$name" --build-id "$bid" --released "$now"
    $KC sign $V/releases/$seq/release.json --key $KD/relR.key.pem >/dev/null
    ls -la $V/releases/$seq/ ;;
  rot)
    rexp=$(date -u -d "+12 months" +%FT%TZ)
    rm -rf $LAB/root-good $LAB/root-evil $LAB/root-chain3 $LAB/root-skip; mkdir $LAB/root-good $LAB/root-evil $LAB/root-chain3 $LAB/root-skip
    $KC rotate $LAB/root1.json $LAB/root-good/2.root.json --release $KD/relR2.pub.pem --expires $rexp >/dev/null
    $KC sign $LAB/root-good/2.root.json --key $KD/rootA.key.pem >/dev/null
    cp $LAB/root-good/2.root.json $LAB/root-evil/; $KC sign $LAB/root-evil/2.root.json --key $KD/evil.key.pem >/dev/null
    cp $LAB/root-good/2.root.json* $LAB/root-chain3/
    $KC rotate $LAB/root-good/2.root.json $LAB/root-chain3/3.root.json --release $KD/relR.pub.pem --expires $rexp >/dev/null
    $KC sign $LAB/root-chain3/3.root.json --key $KD/rootA.key.pem >/dev/null
    cp $LAB/root-chain3/3.root.json* $LAB/root-skip/
    $KC sign $V/releases/2/release.json --key $KD/relR2.key.pem --append >/dev/null
    now=$(date -u +%FT%TZ); exp=$(date -u -d "+14 days" +%FT%TZ)
    for c in "R2 30"; do set -- $c; d=$LAB/pub/channels-$1; mkdir -p $d; rm -f $d/test.json $d/test.json.sig
      $KC channel-new $d/test.json --channel test --seq $2 --release $V/releases/2/release.json --url releases/2/release.json --signed-at $now --expires $exp >/dev/null
      $KC sign $d/test.json --key $KD/relR2.key.pem >/dev/null; done
    ls -R $LAB/root-* ;;
  chans)
    mk() { # NAME CHANNELSEQ RELSEQ SIGNED EXPIRES
      d=$LAB/pub/channels-$1; mkdir -p $d; rm -f $d/test.json $d/test.json.sig
      $KC channel-new $d/test.json --channel test --seq $2 --release $V/releases/$3/release.json --url releases/$3/release.json --signed-at $4 --expires $5 >/dev/null
      $KC sign $d/test.json --key $KD/relR.key.pem >/dev/null; }
    mk A 1 1 $now $exp
    mk B 2 2 $now $exp
    mk C 3 3 $now $exp
    mk stale 5 2 2026-12-10T10:00:00Z 2026-12-20T10:00:00Z
    mk oldrel 6 1 $now $exp
    mk D 10 4 $now $exp
    mk E 11 5 $now $exp
    mk F 12 6 $now $exp
    mk G 13 7 $now $exp
    mk H 14 8 $now $exp
    mk I 15 9 $now $exp
    mk K 16 10 $now $exp
    mk L 17 11 $now $exp
    ls -R $LAB/pub/channels-* ;;
esac
