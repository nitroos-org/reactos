#!/bin/bash
# host/build.sh TREE OUTDIR [san]  -- build the verification core on the Linux host (TREE = the NitroOS source tree with mbedtls).
set -e
T=${1:?tree}; O=${2:?out}; SAN=${3:-}; H=$(cd "$(dirname "$0")" && pwd); A=$H/..; N=$T/base/system/nitro-update
mkdir -p "$O"
MB=$T/dll/3rdparty/mbedtls
CF="-O1 -g -Wall -Wextra -Wno-unused-parameter -I$N -I$A -I$N/mbedtls_config -I$T/sdk/include/reactos/libs -I$T/sdk/include/reactos/libs/mbedtls -DMBEDTLS_CONFIG_FILE=\"nu_mbedtls_config.h\""
[ "$SAN" = san ] && CF="$CF -fsanitize=address,undefined -fno-sanitize-recover=undefined"
for f in bignum rsa rsa_internal sha256 platform platform_util md md_wrap oid asn1parse; do gcc $CF -w -c $MB/$f.c -o $O/mb_$f.o; done
for f in nu_json nu_crypto nu_verify nu_plan nu_txn; do gcc $CF -c $N/$f.c -o $O/$f.o; done; gcc $CF -c $A/nu_vecrun.c -o $O/nu_vecrun.o
gcc $CF $A/host/nu_host_vectors.c $O/*.o -lz -o $O/nu_host_vectors
gcc $CF $A/host/nu_dest_scan.c $O/nu_json.o $O/nu_crypto.o $O/nu_verify.o $O/nu_plan.o $O/mb_*.o -lz -o $O/nu_dest_scan
gcc $CF $A/host/nu_txn_host.c $A/nu_fakefs.c $O/nu_json.o $O/nu_crypto.o $O/nu_verify.o $O/nu_plan.o $O/nu_txn.o $O/mb_*.o -lz -o $O/nu_txn_host
python3 -I $H/nu_components_check.py $T
echo built $O/nu_host_vectors
gcc $CF $A/host/nu_jfuzz.c $A/nu_fakefs.c $O/nu_json.o $O/nu_crypto.o $O/nu_verify.o $O/nu_plan.o $O/nu_txn.o $O/mb_*.o -lz -o $O/nu_jfuzz
echo built $O/nu_jfuzz
gcc $CF -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc $A/host/nu_oom.c $O/nu_json.o $O/nu_crypto.o $O/nu_verify.o $O/nu_plan.o $O/mb_*.o -lz -o $O/nu_oom
echo built $O/nu_oom
if [ "$SAN" = san ]; then
  gcc $CF $A/host/nu_fuzz.c $(ls $O/*.o | grep -v -e nu_verify.o | tr "\n" " ") -lz -o $O/nu_fuzz 2>&1 | head -20
  echo built $O/nu_fuzz
fi
