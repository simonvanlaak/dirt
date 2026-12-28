#!/usr/bin/env bash
# Build bin/dirt for this checkout from the latest verified GitHub Release.
# Run from the repository root of a full-history clone.
set -euo pipefail
# Compiling the full compiler exceeds the 4 GiB default.
export DIRT_MAX_MEM_MB="${DIRT_MAX_MEM_MB:-12000}"
mkdir -p bin
rm -f dirt.db dirt.db-wal dirt.db-shm
unset DIRT_DB DIRT_BRANCH
work="$(mktemp -d "${RUNNER_TEMP:-${TMPDIR:-/tmp}}/dirt-bridge-XXXXXX")"
trap 'rm -rf "$work"' EXIT

resolved="$(curl -fsSL -o /dev/null -w '%{url_effective}' https://github.com/simonvanlaak/dirt/releases/latest)"
tag="${resolved##*/}"
echo "Bootstrapping from GitHub Release: $tag"
base="https://github.com/simonvanlaak/dirt/releases/download/$tag"
curl -fsSL "$base/dirt-linux-x86_64" -o "$work/dirt-linux-x86_64"
curl -fsSL "$base/SHA256SUMS" -o "$work/SHA256SUMS"
(cd "$work" && grep ' dirt-linux-x86_64$' SHA256SUMS | sha256sum -c -)
seed="$work/dirt-linux-x86_64"
chmod +x "$seed"

# The release may lack memory and language fixes that newer source relies on, so
# it only compiles this source. The result then proves the unmodified source and
# rebuilds itself until two stages are identical.
while IFS= read -r file; do
  [ -z "$file" ] || { cat "src/$file"; echo; }
done < src/_manifest.txt > "$work/head.dirt"
"$seed" "$work/head.dirt" "$work/stage1" --no-laws --no-budgets
"$work/stage1" build --promote
