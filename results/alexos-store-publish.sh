#!/usr/bin/env bash
# publish.sh -- publish a package file into the Alex OS app store on alexos-host.
#
# Usage: publish.sh <file> <NAME> <Title> <Description> [version] [publisher] [caps] [shot-url]
#
# Copies <file> into packages/, computes its SHA-256 on the spot, and
# inserts or replaces the NAME line in catalog.txt (idempotent: re-running
# with the same NAME updates the line instead of duplicating it).
# Catalog line format (kernel src/store.c parse_catalog):
#   NAME|Title|Description|URL[|sha256][|ed25519-sig][|key=value ...]
# The key=value fields are the Ubuntu-#11 detail set: ver=, pub=
# (publisher), size= (bytes, computed here from the file), caps=
# (declared permissions), shot= (screenshot URL, recorded only).
# NAME must be [a-z0-9_-]{1,19}; Title/Description and the optional
# fields must not contain '|'.
set -euo pipefail

STORE_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BASE_URL="http://192.168.101.18:8123"
CATALOG="$STORE_DIR/catalog.txt"
PKGDIR="$STORE_DIR/packages"

file=${1:-}; name=${2:-}; title=${3:-}; desc=${4:-}
ver=${5:-}; pub=${6:-}; caps=${7:-}; shot=${8:-}
if [ -z "$file" ] || [ -z "$name" ] || [ -z "$title" ] || [ -z "$desc" ]; then
  echo "usage: $0 <file> <NAME> <Title> <Description> [version] [publisher] [caps] [shot-url]" >&2
  exit 2
fi
[ -f "$file" ] || { echo "no such file: $file" >&2; exit 2; }
case "$name" in
  *[!a-z0-9_-]*|"") echo "NAME must match [a-z0-9_-]{1,19}" >&2; exit 2 ;;
esac
[ "${#name}" -le 19 ] || { echo "NAME too long (max 19 chars)" >&2; exit 2; }
case "$title$desc$ver$pub$caps$shot" in
  *"|"*) echo "fields must not contain '|'" >&2; exit 2 ;;
esac

mkdir -p "$PKGDIR"
[ -f "$CATALOG" ] || : > "$CATALOG"
base=$(basename "$file")
cp -f "$file" "$PKGDIR/$base"
sha=$(sha256sum "$PKGDIR/$base" | awk '{print $1}')
size=$(stat -c %s "$PKGDIR/$base")
url="$BASE_URL/packages/$base"
line="$name|$title|$desc|$url|$sha"
[ -n "$ver" ]  && line="$line|ver=$ver"
[ -n "$pub" ]  && line="$line|pub=$pub"
line="$line|size=$size"
[ -n "$caps" ] && line="$line|caps=$caps"
[ -n "$shot" ] && line="$line|shot=$shot"

tmp=$(mktemp)
# Keep comment lines and every other app's line; drop this NAME's old line.
awk -F'|' -v n="$name" '($0 ~ /^#/) || ($1 != n)' "$CATALOG" > "$tmp"
echo "$line" >> "$tmp"
mv "$tmp" "$CATALOG"
echo "published: $line"
