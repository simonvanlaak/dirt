#!/usr/bin/env bash
# The seed is the released compiler that builds main. .github/seed pins it, so
# what a commit is built with does not depend on the day it is built.
#
# seed.sh PIN_FILE       print the path of the pinned compiler, downloading it once
# seed.sh --pin TAG      pin another release. Commit .github/seed afterwards
#
# Move the pin when Dirt's own source needs newer syntax/types or when a newer
# verified release materially improves bootstrap speed or memory usage.
# Newer proofs and rules do not need it.
set -euo pipefail
releases=https://github.com/simonvanlaak/dirt/releases/download
asset=dirt-linux-x86_64
valid() { [[ "$1" =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ && "$2" =~ ^[0-9a-f]{64}$ ]]; }

if [ "${1:-}" = --pin ]; then
  tag="${2:?usage: seed.sh --pin TAG}"
  sum="$(curl -fsSL --retry 3 "$releases/$tag/SHA256SUMS" | awk -v f="$asset" '$2 == f { print $1 }')"
  valid "$tag" "$sum" || { echo "error: release '$tag' has no checksum for $asset" >&2; exit 1; }
  pin="$(cd "$(dirname "$0")/.." && pwd)/seed"
  printf 'tag=%s\nsha256=%s\n' "$tag" "$sum" > "$pin.new"
  mv -f "$pin.new" "$pin"
  exit 0
fi

pin="${1:?usage: seed.sh PIN_FILE | --pin TAG}"
tag="$(sed -n 's/^tag=//p' "$pin")"
sum="$(sed -n 's/^sha256=//p' "$pin")"
valid "$tag" "$sum" || { echo "error: $pin is not a valid pin" >&2; exit 1; }
matches() { [ -f "$1" ] && printf '%s  %s\n' "$sum" "$1" | sha256sum --check --status; }

dir="${XDG_CACHE_HOME:-$HOME/.cache}/dirt/seed"
bin="$dir/$sum"
if ! { [ -x "$bin" ] && matches "$bin"; }; then
  mkdir -p "$dir"
  tmp="$(mktemp "$dir/.new-XXXXXX")"
  trap 'rm -f "$tmp"' EXIT
  curl -fsSL --retry 3 "$releases/$tag/$asset" -o "$tmp"
  matches "$tmp" || { echo "error: $asset from $tag does not match the pinned checksum" >&2; exit 1; }
  chmod 755 "$tmp"
  mv -f "$tmp" "$bin"
fi
echo "Seed: $tag ($sum)" >&2
echo "$bin"
