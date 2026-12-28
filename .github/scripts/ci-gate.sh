#!/usr/bin/env bash
# The complete CI gate. GitHub Actions runs it, and Dirt runs it on the exact
# commit before pushing main. Add checks here, never only in a workflow.
# Run from the repository root of a full-history clone.
set -euo pipefail
export DIRT_TEST_TIMEOUT="${DIRT_TEST_TIMEOUT:-240}"
# Full compiler verification and host tests exceed the 4 GiB default.
export DIRT_MAX_MEM_MB="${DIRT_MAX_MEM_MB:-12000}"
export GIT_AUTHOR_NAME=dirt-ci GIT_AUTHOR_EMAIL=dirt-ci@users.noreply.github.com
export GIT_COMMITTER_NAME=dirt-ci GIT_COMMITTER_EMAIL=dirt-ci@users.noreply.github.com
root=$PWD
step() { printf '\n== %s\n' "$*"; }

if [ ! -x bin/dirt ]; then
  step "Bootstrap from the latest release and verify the 3-stage fixpoint"
  bash .github/scripts/bootstrap-dirt.sh
fi
export PATH="$root/bin:$PATH" DIRT_BRANCH_BIN="$root/bin/dirt"
work="$(mktemp -d "${RUNNER_TEMP:-${TMPDIR:-/tmp}}/dirt-gate-XXXXXX")"
trap 'rm -rf "$work"' EXIT

step "Structural and dependency budgets (Axiom 5)"
dirt check src/ --budgets

step "Published bags in clean consumers"
for bag in bags/*/*.bag; do
  spec="$(sed -n 's/^PKG://p' "$bag" | head -n 1)"
  db="$work/$(basename "$bag").db"
  dirt init "$db"
  dirt branch create "$db" consumer
  DIRT_BAGS_DIR="$root/bags" dirt bag add "$db" consumer "$spec"
  dirt check "$db" consumer
done

step "@dirt/json from source"
bash .github/scripts/build-json-bag.sh "$work/dist"

step "CLI, guide and generated skill"
dirt --version
dirt guide --verify
dirt guide skill --install "$work/SKILL.md"
diff -u .agents/skills/dirt/SKILL.md "$work/SKILL.md"

step "Types, laws and every host test"
dirt status
if [ -n "${GH_TOKEN:-}" ]; then dirt db cache pull || true; fi
dirt check --no-tests
dirt test --no-cache
