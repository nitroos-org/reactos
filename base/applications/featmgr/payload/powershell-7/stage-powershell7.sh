#!/bin/bash
# Stage the official PowerShell 7 LTS x64 MSI (MIT, github.com/PowerShell/PowerShell) next to this script so that the
# image carries it (CMakeLists.txt, "PowerShell 7 preinstall") and setup installs it silently on amd64.
#
#   stage-powershell7.sh [OUTFILE]      (default: PowerShell-x64.msi next to this script; the image uses that fixed name)
#   stage-powershell7.sh --installed-bytes [OUTFILE]
#       the same, and the last line printed is the size of the files the MSI installs, in bytes (the sum of the files of
#       the cabinets inside the package, read with 7z/7za/7zz from the verified MSI itself; there is no number to keep
#       up to date). It is cached next to the MSI, keyed by the MSI's SHA-256. Exit 5 when no 7-Zip is found or the MSI
#       has no embedded cabinet: the build then shows no installed size for the component.
#
# The MSI (~112 MiB) is NOT in git. It is downloaded from the pinned release URL and verified against the pinned
# SHA-256 (the value in the release's hashes.sha256 and in the GitHub asset digest). Set POWERSHELL7_MSI=/path/to.msi
# to use a local copy instead of downloading (offline build host / CI mirror); it is verified against the same pin.
# The pin is the single source of truth shared with catalog/powershell-7.ini and powershell-7.txt (keep all three equal).
#
# Exit 0 = OUTFILE present and verified (or already was; no network is used then). Any failure exits non-zero, prints
# a one-line reason as its last line and leaves no partial file; the build then goes on WITHOUT the MSI (no preinstall;
# the Optional Features entry downloads it at install time). Exit codes: 1 verify failure, 3 no downloader, 4 download.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
VERSION=7.6.9
FILE=PowerShell-$VERSION-win-x64.msi
URL=https://github.com/PowerShell/PowerShell/releases/download/v$VERSION/$FILE
SHA256=50d33c7494aaf82b987cfd4de3f232d04f91fdd4c0deeca8a669cced3e7cf8f9
WANT_BYTES=0
if [ "${1:-}" = "--installed-bytes" ]; then WANT_BYTES=1; shift; fi
OUT=${1:-$HERE/PowerShell-x64.msi}
NAME=stage-powershell7

die() { echo "$NAME: $*" >&2; exit "${RC:-1}"; }
have() { [ -f "$1" ] && [ "$(sha256sum "$1" | cut -d' ' -f1)" = "$SHA256" ]; }

# Print the installed size of the verified MSI $OUT (the caller has checked it): sum of the sizes of the files in the
# cabinets embedded in it. Cached in $OUT.installed-bytes as "<sha256> <bytes>"; a cache of another MSI is ignored.
installed_bytes() {
  local cache="$OUT.installed-bytes" sz tmp total=0 n=0 cab s
  if [ -f "$cache" ] && [ "$(cut -d' ' -f1 "$cache")" = "$SHA256" ]; then
    sz=$(cut -d' ' -f2 "$cache")
    case "$sz" in ''|*[!0-9]*) ;; *) echo "$sz"; return 0;; esac
  fi
  sz=
  for s in 7z 7za 7zz; do command -v "$s" >/dev/null 2>&1 && { sz=$s; break; }; done
  [ -n "$sz" ] || RC=5 die "no 7z/7za/7zz: the installed size of the MSI cannot be read"
  tmp=$(mktemp -d "$(dirname "$OUT")/.stage-powershell7.XXXXXX") || die "mktemp failed"
  "$sz" e -y -bso0 -bsp0 -o"$tmp" "$OUT" '*.cab' >/dev/null 2>&1 || true
  for cab in "$tmp"/*.cab; do
    [ -f "$cab" ] || continue
    s=$("$sz" l -slt "$cab" 2>/dev/null | awk '/^Size = /{t+=$3} END{printf "%d", t}')
    total=$((total + s)); n=$((n + 1))
  done
  rm -rf "$tmp"
  [ "$n" -gt 0 ] && [ "$total" -gt 0 ] || RC=5 die "the MSI has no embedded cabinet to read the installed size from"
  echo "$SHA256 $total" > "$cache"
  echo "$total"
}

mkdir -p "$(dirname "$OUT")" || die "cannot create $(dirname "$OUT")"
# serialize concurrent configures of a shared source tree (amd64 Debug + amd64 Release)
exec 9>"$HERE/.stage-powershell7.lock" || die "cannot open the lock file"
flock 9

if have "$OUT"; then
  echo "$NAME: PowerShell $VERSION already staged and verified (sha256 ${SHA256:0:8})"
  [ "$WANT_BYTES" = 1 ] && installed_bytes
  exit 0
fi

TMP=$(mktemp "$(dirname "$OUT")/.stage-powershell7.XXXXXX") || die "mktemp failed"
trap 'rm -f "$TMP"' EXIT
if [ -n "${POWERSHELL7_MSI:-}" ]; then
  cp "$POWERSHELL7_MSI" "$TMP" || die "cannot read $POWERSHELL7_MSI"
elif command -v curl >/dev/null 2>&1; then
  curl -fsSL --connect-timeout 15 --max-time 600 --retry 2 -o "$TMP" "$URL" || RC=4 die "download of $URL failed"
elif command -v wget >/dev/null 2>&1; then
  wget -q --timeout=60 --tries=3 -O "$TMP" "$URL" || RC=4 die "download of $URL failed"
else
  RC=3 die "neither curl nor wget found (set POWERSHELL7_MSI=<local msi>)"
fi
have "$TMP" || die "SHA-256 of the downloaded MSI is not the pinned ${SHA256:0:16}...; refusing it"
chmod 644 "$TMP"
mv -f "$TMP" "$OUT"
trap - EXIT
echo "$NAME: staged $FILE as $(basename "$OUT") (sha256 ${SHA256:0:8})"
[ "$WANT_BYTES" = 1 ] && installed_bytes
exit 0
