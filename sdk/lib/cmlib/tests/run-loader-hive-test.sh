#!/bin/sh
# Build and run the test of the boot loader's hive loading (LoaderHive.c) against the in-tree loader and cmlib.
# Usage: run-loader-hive-test.sh [output-binary]
#   CFLAGS="-fsanitize=address,undefined" runs it with the sanitizers (ASAN_OPTIONS=detect_leaks=0).
# Exit code 0 = PASS; a failed check, a crash or a signal = FAIL.
set -e
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=${ROOT:-$(CDPATH= cd -- "$HERE/../../../.." && pwd)}
CMLIB="$ROOT/sdk/lib/cmlib"
NTLDR="$ROOT/boot/freeldr/freeldr/ntldr"
OUT=${1:-/tmp/loader_hive_test}
CC=${CC:-cc}

# The parts of the two loader files that no test calls use functions that are not here: the linker drops them
"$CC" -std=gnu99 -fshort-wchar -Wno-multichar -g ${CFLAGS:-} -ffunction-sections -Wl,--gc-sections \
    -D_BLDR_ -DCMLIB_HOST -DNASSERT -DTARGET_amd64 -D_NTSYSTEM_ -D__NO_CTYPE_INLINES -D__REACTOS__ \
    -I"$HERE/freeldr-host" -I"$CMLIB" -I"$ROOT/sdk/include/host" -I"$HERE" -I"$NTLDR" -I"$ROOT/ntoskrnl/include" \
    "$HERE/LoaderHive.c" "$NTLDR/registry.c" "$NTLDR/wlregistry.c" \
    "$CMLIB"/hiveinit.c "$CMLIB"/hivecell.c "$CMLIB"/hivesum.c "$CMLIB"/hivebin.c \
    "$CMLIB"/hivewrt.c "$CMLIB"/cmindex.c "$CMLIB"/cmname.c "$CMLIB"/cmkeydel.c \
    "$CMLIB"/cminit.c "$CMLIB"/cmvalue.c "$CMLIB"/cmse.c "$CMLIB"/cmcheck.c "$CMLIB"/cmheal.c \
    -o "$OUT"

echo "built: $OUT"
"$OUT"
