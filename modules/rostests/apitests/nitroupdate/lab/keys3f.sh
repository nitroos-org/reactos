#!/bin/bash
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
: ${LABROOT:?directory of the lab box (holds keys-throwaway/, tooling-update/)}; export LABROOT
# keys3f.sh -- the THROWAWAY keys of the lab (outside every repository, deleted when the lab is) and the pinned root of the lab image: two root keys, one
# release key, a key that is never pinned (a signature by it must be refused) and a second release key; the root names the lab mirror (plain http on
# the lab bridge, allowed by the root of this test build only). ids.txt holds their key ids: the test driver takes them as the key ids of TEST material.
set -euo pipefail
K=$LABROOT; LAB=$K/${LABDIR:-lab3f}; KD=$K/keys-throwaway; KC=$K/tooling-update/nitro-keyctl/nitro-keyctl
mkdir -p $LAB $KD
for k in rootA rootB relR evil relR2; do [ -f $KD/$k.key.pem ] || $KC keygen $k $KD >/dev/null; done
cd $LAB
$KC root-new root1.json --version 1 --expires "$(date -u -d '+12 months' +%FT%TZ)" --root $KD/rootA.pub.pem,$KD/rootB.pub.pem --release $KD/relR.pub.pem \
    --release-threshold 1 --mirror http://10.77.0.1:8099/updates/v1/ --allow-http
: > ids.txt
for k in rootA rootB relR evil relR2; do openssl pkey -pubin -in $KD/$k.pub.pem -outform DER | sha256sum | cut -c1-16 >> ids.txt; done
echo "keys and root: $(grep -c . ids.txt) key ids in $LAB/ids.txt"
