# Dirt

Dirt is a programming language optimized for agentic coding that stores code as queryable data, enforces explicit contracts and structural budgets, and verifies behavior through types, proofs, and executable examples.

For all Dirt inspection, queries, and edits, load the [`dirt` skill](.agents/skills/dirt/SKILL.md) (or run `dirt guide skill`), prefer the native `dirt` MCP tools (`read`, `edit`, `write`, `grep`, `glob`, `exec` including Code Mode `exec({ code })`), and fall back to `dirt` CLI commands only when MCP is unavailable or lacks the command or flag. Never use `rg`, `git`, or read/edit `src/*.dirt` mirror files (which are hidden locally via git sparse-checkout and created ephemerally in `/tmp` only on `dirt merge`).

Once work on a Dirt branch is done, get one review from a different model (see below), then run `dirt merge` into `main` immediately without asking for approval (`dirt merge` enforces all verification gates, but not the review). For changes that touch only Git-tracked files and not `dirt.db`, such as this file, commit and push to `main` with Git after the review instead.

## Change posture

- Dirt is pre-1.0. Prefer breaking changes, caller migrations, and deleting the old path over compatibility shims, fallback flags, or two mechanisms for one job. Only keep an old path temporarily when `.github/seed` needs it to bootstrap (delete once the pin advances); break published bags with a version bump and stated migration.
- Take bold, clean-slate bets on design, syntax, CLI, and refactors; branches and `dirt check` make them cheap. Never weaken soundness, proofs, cryptography, capability boundaries, or `dirt.db` integrity—when both apply, guarantees win (not keeping the old path).

## Model review before merge

Every change, including docs and config, gets exactly one review by a different model before it merges:

| Author | Reviewer | `delegate_task` target |
| --- | --- | --- |
| Opus (any Claude model) | Astra | `codex` / `gpt-6.3-astra` |
| Astra (any GPT model) | Neon | `antigravity` / `gemini-4-neon` |
| Neon (any Gemini model) | Opus | `claudeAgent` / `claude-opus-5-6` |

- The author is the model that wrote most of the change. If the reviewer is unavailable, use the remaining model in the table and say so. Never review your own change or merge unreviewed.
- For Dirt changes, run `dirt check` first. Give the reviewer the branch, the intent, and the diff, without your own verdict. Ask for what the gates cannot prove: wrong or weak contracts, laws that miss the intent, unneeded capabilities, and unrelated changes. Diff size or breakage alone is not a finding when the change matches the intent.
- The reviewer reads the list of edited and removed laws and tests that `dirt check --gates` and `dirt merge` print, and flags each one that hides a lost guarantee. The reviewer also flags any rule that should hold for all inputs but is tested only by examples, when a law or refinement would prove it.
- The reviewer is read-only: it reports findings and does not edit, merge, or start another review. If `dirt merge` opens a PR that needs a model verdict, the same reviewer records it with `dirt pr approve` or `dirt pr reject`; that is part of the same review.
- The author fixes valid findings, or states why a finding is rejected, reruns `dirt check` for Dirt changes, and merges. Do not start a second review round.

## Cryptography

- Never implement a cryptographic primitive (hash, MAC, cipher, signature, key exchange, KDF, random generator, constant-time compare) in Dirt code. Native code calls libcrypto through `Rt.Crypto`. Workers call WebCrypto through `Cf.Host.template`.
- Every crypto call fails closed when the library, a symbol, or the call itself fails. Keys never reach files, process arguments, or subprocesses.
- BLAKE3 in `Rt.Data` is the only exception. Use it for content addressing, never for secrets, passwords, or authentication.

## Axioms
1. Syntax, tooling, and diagnostics optimize for agent priors and established conventions, not human ergonomics.
2. Code is canonical, queryable structure, not text files.
3. Types, effects, and proofs establish universal properties, each stated once; executable examples verify specific behavior.
4. All effects and capabilities are explicit in contracts; ambient authority is forbidden.
5. Structural and dependency budgets are compile errors, not conventions.
6. The control level decides which changes need PR approval: every change (`all`), boundary and capability shifts (`contract`, the default), or none (`yolo`).
7. Builds and verdicts are pure functions of declared inputs and toolchains, never host state.
8. The toolchain is self-hosted and minimal, emitting standalone artifacts without a heavy runtime.
9. Unchanged work is reusable by construction. Recomputation follows dependency boundaries.
