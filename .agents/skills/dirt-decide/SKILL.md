---
name: dirt-decide
description: >-
  Decide a Dirt language, CLI, tooling or proof design question. Use when
  several designs are reasonable and the choice will last, or when asked
  "how should Dirt do X" or "how do other languages do this". Not for bugs
  with one right fix.
---
# Decide a Dirt design question

Research, then axioms, then the long term. Return one decision, not a menu.

## 0. Frame it

1. Write the question in one sentence. Split parts that can be answered apart.
2. Reproduce today's behavior on `main` with the `dirt` skill. Check compiled
   and interpreted code when both can run it. A bug found here can change the
   question.
3. Look for an earlier decision: `dirt log`, `AGENTS.md`, project memory and
   past threads. If one answers it and the axioms and facts have not changed,
   apply it and stop. If they changed, or the user wants it reconsidered, use it
   as the baseline option.

## 1. Research other languages

- Cover every **core** language below, plus the **topic** rows that fit.
- Run the same small case in each language you can. Otherwise read its source
  or docs. Label every finding `ran`, `source`, `docs` or `recall`. Never let
  a `recall` finding decide the result.
- Record what each one does, why, and what it regrets or changed later.
- "It has no answer" is a finding. Do not drop the row.
- This is evidence, not a vote. TypeScript, Python, Rust and Go show what
  agents expect. Blood, Bend and Rattle show what new agent and proof
  languages chose.

## 2. Test options against the axioms

1. List three to six options. Include "change nothing", at least one breaking
   clean-slate option, and at least one combination.
2. Read the axioms from `AGENTS.md` on `origin/main`. Do not use a remembered
   copy, because they change.
3. For each option, mark each axiom **helps**, **neutral** or **breaks**, with a
   reason. Skip axioms that are neutral for every option.
4. Drop options that break an axiom or keep two mechanisms for one job (except
   temporary `.github/seed` bootstrap overlap). Do not add up marks.
5. Remove an option when another is at least as good on every axiom and better
   on one (**helps** beats **neutral**). If one option is left, it wins: go to
   step 4. Otherwise take only the options left into step 3.

If every option breaks an axiom, stop and ask the user which one gives way.

## 3. Break ties with the long term

Of the options left, pick the best for the language in the long run. Ask:

- Which would we choose if migration were free?
- Which leaves one rule instead of two?
- Which still works with 100 agents and ten times the code?
- Which mistake would be hardest to undo?

Effort and migration cost set the order of the work, not the winner.

## 4. Report

1. The decision, with a before and after example.
2. The language table, with evidence labels and links.
3. The options against the axioms, and why each loser lost.
4. Whether step 2 or step 3 decided it.
5. What it costs or breaks, the build order, and what would prove it wrong.
6. Any earlier advice it reverses.

Deciding is not building. Implement only if asked, and put the reason in
`--msg` so `dirt log` keeps it. Ask the user only when an axiom must give way
or only they know a needed fact.

## Language catalog

### Core: check every time

| Language | Ask it about | Where to look |
|---|---|---|
| Blood | Closest agent-first rival: effects, `needs`/`fails`, layers, CLI, agent skill, diagnostics, UI, infrastructure | `github.com/anomalyco/blood`: `skills/blood/`, `docs/guide/`, `std/`; `blood guide` |
| Bend | Proof terms, laws, proof kernel, tests versus proofs, effects at the edge | `github.com/bendlang/bend`: `guide/GUIDE.md`, `tests/`, `WONTFIX.txt` (reasons) |
| Rattle | Contracts, proofs down to the binary, what stays trusted | `github.com/anthropics/rattle`: `skills/rattle/`, `rattle/reference/RULES.md`, `rattle/RELATED_WORK.md` |
| TypeScript / JavaScript | Agent expectations, web and Worker hosts, JSON, async, packages | Node, TC39 proposals, TypeScript handbook |
| Rust | Syntax agents reach for, `Result`, traits, diagnostics, Cargo | `rustc`, the Reference, RFCs |
| Python | One-line queries, data display, comprehensions | `python3`, PEPs |
| Go | Small standard library, formatting, tooling defaults, concurrency | `pkg.go.dev`, Go proposals |

### By topic: add when it fits

| Topic | Check |
|---|---|
| Proof kernels, tactics, verified parsers | Lean 4, Rocq, Agda, Idris 2, Isabelle |
| Automatic proofs and contracts | Dafny, Verus, F*, Liquid Haskell, Ada SPARK |
| Memory without a tracing collector | Koka (Perceus), Lean 4 (Counting Immutable Beans), Rust, Zig, Swift |
| Effects and capabilities | Koka, OCaml 5, Austral, Pony |
| Code stored as data | Unison, Darklang |
| Error traces, overflow operators | Zig |
| Concurrency and isolation | Erlang, Elixir, Gleam, Go |
| UI state and determinism | Elm, plus current web UI libraries |
| Builds, caching, test scheduling | Bazel, Cargo, nextest, Ninja, rust-analyzer (Salsa) |
| CLI output for agents | `blood`, AXI (`github.com/kunchenguid/axi`), `gh`, `jq` |

Seeded on 2026-12-28 from the languages named in this project's threads. When a
decision relies on a language that is missing here, name it in the report, and
add it here if you may edit the repo.
