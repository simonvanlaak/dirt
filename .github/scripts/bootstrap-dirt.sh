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

if [ "$tag" = v0.132.0 ]; then
  # v0.132.0 cannot prove the current laws or parse the renamed CLI handlers.
  # Hop 1 promotes the verifier from a revision that the release fully verifies.
  echo "88ccc6d412fe00247374c4348aca1208c84ad04716bcb5458bc659b49dc834ad  $seed" | sha256sum -c -
  rev=1321a1dd0029888e7f3f9d59b6ae16c075048531
  echo "Building verified intermediate compiler at $rev"
  mkdir -p "$work/hop1/bin" "$work/hop2/bin"
  git archive "$rev" src | tar -x -C "$work/hop1"
  (cd "$work/hop1" && "$seed" build --promote)
  echo "6ad30b9fc3c9776e5e7d88b0d9ed06634724342df36cec2005c4b79f058a53a8  $work/hop1/bin/dirt" | sha256sum -c -

  # Hop 2 accepts the renamed registrations and builds an unverified stage-1
  # compiler. The final promote below verifies unmodified source with it.
  git archive "$rev" src | tar -x -C "$work/hop2"
  cli="$work/hop2/src/Parse/Cli.dirt"
  grep -q 'CliOps:build:Boot.cmd_build' "$cli"
  sed -i 's/CliOps:build:Boot.cmd_build/& CliOps:build:Cli.Build.cmd_build CliServe:shovel:Cli.Shovel.cmd_shovel CliServe:lsp:Cli.Lsp.cmd_lsp/' "$cli"
  (cd "$work/hop2" && "$work/hop1/bin/dirt" build --no-laws bin/dirt)
  while IFS= read -r file; do
    [ -z "$file" ] || { cat "src/$file"; echo; }
  done < src/_manifest.txt > "$work/head.dirt"
  "$work/hop2/bin/dirt" "$work/head.dirt" "$work/stage1" --no-laws --no-budgets
  seed="$work/stage1"
fi

"$seed" build --promote
