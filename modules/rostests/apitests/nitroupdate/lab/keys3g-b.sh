#!/bin/bash
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
: ${LABROOT:?directory of the lab box (holds keys-throwaway/, tooling-update/)}; export LABROOT
# keys3g-b.sh -- after keys3f.sh: the roots of the rows with two mirrors and with https, and the lab's own certificate authority (made here, kept under
# $LAB/ca and deleted with the lab (leaf.* is for 10.77.0.1 and served on port 8443, leafbad.* is for 10.77.0.9 and served on 8444: the host name in the
# root's mirror address does not match it); its certificate is put into the Root store of throwaway lab disks only, by the row itself). The roots carry the keys of
# root1.json; they are lab files given to the test driver, never the root of an image.
set -euo pipefail
K=$LABROOT; LAB=$K/${LABDIR:-lab3g}; KD=$K/keys-throwaway; KC=$K/tooling-update/nitro-keyctl/nitro-keyctl
mkdir -p $LAB/extra $LAB/ca; cd $LAB
exp=$(date -u -d '+12 months' +%FT%TZ)
rn() { out=$1; shift; $KC root-new $out --version 1 --expires "$exp" --root $KD/rootA.pub.pem,$KD/rootB.pub.pem --release $KD/relR.pub.pem --release-threshold 1 "$@" >/dev/null; }
rn extra/rootfo.json --mirror http://10.77.0.1:8099/updates/v1/ --mirror http://10.77.0.1:8100/updates/v1/ --allow-http
rn extra/rootplain.json --mirror http://10.77.0.1:8099/updates/v1/
rn extra/roottls.json --mirror https://10.77.0.1:8443/updates/v1/
rn extra/roottlsbad.json --mirror https://10.77.0.1:8444/updates/v1/
cd ca
[ -f ca.key ] || openssl req -x509 -newkey rsa:3072 -nodes -keyout ca.key -out ca.crt -days 30 -subj "/CN=NitroOS lab CA (throwaway)" 2>/dev/null
leaf() { # name ip
  openssl req -newkey rsa:3072 -nodes -keyout $1.key -out $1.csr -subj "/CN=$2" 2>/dev/null
  printf 'subjectAltName=IP:%s\nextendedKeyUsage=serverAuth\nbasicConstraints=CA:FALSE\n' $2 > $1.ext
  openssl x509 -req -in $1.csr -CA ca.crt -CAkey ca.key -CAcreateserial -out $1.crt -days 30 -extfile $1.ext 2>/dev/null; }
leaf leaf 10.77.0.1; leaf leafbad 10.77.0.9
cp ca.crt ../extra/labca.crt
ls -l . ../extra
