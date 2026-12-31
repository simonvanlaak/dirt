#!/usr/bin/env bash
# Run from the repository root with the bootstrapped compiler on PATH.
set -euo pipefail

root=$PWD
out=${1:?pass an empty output directory}
mkdir -p "$out/json"
out=$(cd "$out" && pwd)
source_file="$root/bags/bags.dirt"
previous="$root/bags/json/dirt_json.bag"
candidate="$out/json/dirt_json.bag"
test ! -e "$candidate"
work=$(mktemp -d "${TMPDIR:-/tmp}/apparent-dev-json-ci-XXXXXX")
trap 'rm -rf "$work"' EXIT
unset DIRT_BRANCH DIRT_DB DIRT_BAGS_DIR

workspace() {
  mkdir "$work/$1"
  cd "$work/$1"
  export DIRT_DB="$PWD/dirt.db"
  dirt init
  dirt branch create verify
  export DIRT_BRANCH=verify
}

workspace mirror
dirt tee --msg 'Load first-party bag mirror' < "$source_file"
dirt find Json --names --full | grep '^Json' > "$work/names"
if [ "$(wc -l < "$work/names")" -eq 0 ]; then
  echo "error: zero-work guard failed: 0 Json definitions found in bags/bags.dirt" >&2
  exit 1
fi
xargs dirt cat --full < "$work/names" > "$work/json.dirt"
mirror_db=$DIRT_DB

# Verify the package alone. Other bags in the mirror have their own gates.
workspace source
dirt tee --msg 'Load @dirt/json source' < "$work/json.dirt"
dirt check 2>&1 | tee "$work/source-check.log"
grep -Fxq 'check: ok' "$work/source-check.log" || {
  echo "error: zero-work guard failed: missing 'check: ok' for @dirt/json" >&2
  exit 1
}
json_law_line="$(grep -E '^laws: [0-9]+/[0-9]+ passed' "$work/source-check.log" | tail -n 1 || true)"
json_law_passed="$(printf '%s\n' "$json_law_line" | sed -n 's/^laws: \([0-9]*\)\/\([0-9]*\) passed.*/\1/p')"
json_law_total="$(printf '%s\n' "$json_law_line" | sed -n 's/^laws: \([0-9]*\)\/\([0-9]*\) passed.*/\2/p')"
if [ -z "$json_law_total" ] || [ "$json_law_total" -eq 0 ] || [ "$json_law_passed" != "$json_law_total" ]; then
  echo "error: zero-work guard failed: expected @dirt/json laws N/N passed (N>0), got '${json_law_line}'" >&2
  exit 1
fi
source_db=$DIRT_DB

export DIRT_DB=$mirror_db
for name in traversal closed; do
  test_name="Test.Bags.selftest_json_$name"
  dirt test --only "$test_name" | tee "$work/$name.log"
  grep -Fxq "host_test_pass: $test_name" "$work/$name.log"
done
# @dirt/jwt reads claims with @dirt/json, so a change here can break token checks.
for name in jwt_tokens jwt_headers jwt_claims sigv4; do
  test_name="Test.Signing.selftest_$name"
  dirt test --only "$test_name" | tee "$work/$name.log"
  grep -Fxq "host_test_pass: $test_name" "$work/$name.log"
done

export DIRT_DB=$source_db

# Seed the version history without adding the old definitions to the build branch.
if [[ -f "$previous" ]]; then
  dirt branch create previous
  dirt bag import "$DIRT_DB" previous "$previous"
fi
dirt bag publish "$DIRT_DB" verify @dirt/json Json "$candidate"
head -n 7 "$candidate" > "$work/header"
grep -Fxq 'PKG:@dirt/json' "$work/header"
grep -Fxq 'NEEDS:' "$work/header"
grep -Fxq 'FFI:' "$work/header"
grep -Fxq -- '---BODY---' "$work/header"
if [[ -f "$previous" ]] && cmp -s <(tail -n +4 "$previous") <(tail -n +4 "$candidate"); then
  cp "$previous" "$candidate"
fi

workspace consumer
DIRT_BAGS_DIR="$out" dirt bag add @dirt/json
dirt check --gates 2>&1 | tee "$work/consumer-gates.log"
grep -Fxq 'gates: ok' "$work/consumer-gates.log" || {
  echo "error: zero-work guard failed: missing 'gates: ok' for @dirt/json consumer" >&2
  exit 1
}
dirt run -e 'Json.get_raw(r#"{"k":[42]}"#,"k")' | grep -Fx 'Some("[42]")'
dirt run -e 'Json.get_str(r#"{"k":"\u00e9\uD83D\uDE80"}"#,"k")' | grep -Fx 'Some("é🚀")'
dirt run -e 'Json.items("[1,]").len()' | grep -Fx '0'
dirt run -e 'Json.items("[1,null,true]").get_str(1)' | grep -Fx 'null'
dirt run -e 'Json.valid("[1e]")' | grep -Fx 'false'
dirt run -e 'Json.get_u64(r#"{"k":42}"#,"k")' | grep -Fx 'Some(42)'
sha256sum "$candidate"
