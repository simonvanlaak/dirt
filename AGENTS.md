# Dirt

Dirt is a programming language optimized for agentic coding that stores code as queryable data, enforces explicit contracts and structural budgets, and verifies behavior through formal proofs.

For all Dirt inspection, queries, and edits, load the [`dirt` skill](.agents/skills/dirt/SKILL.md) (or run `dirt guide skill`) and use `dirt` CLI commands instead of `rg`, `git`, or reading/editing `src/*.dirt` mirror files (which are hidden locally via git sparse-checkout and created ephemerally in `/tmp` only on `dirt merge`).

Once work on a Dirt branch is done, run `dirt merge` into `main` immediately without asking for approval (`dirt merge` enforces all verification gates).

## Axioms
1. Syntax, tooling, and diagnostics optimize for agent priors and established conventions, not human ergonomics.
2. Code is canonical, queryable structure, not text files.
3. Trust comes from compact, exhaustive proofs, not example tests.
4. All effects and capabilities are explicit in contracts; ambient authority is forbidden.
5. Structural and dependency budgets are compile errors, not conventions.
6. Contract-preserving changes land autonomously; boundary and capability shifts require human approval.
7. Builds and verdicts are pure functions of declared inputs and toolchains, never host state.
8. The toolchain is self-hosted and minimal, emitting standalone artifacts without a heavy runtime.
9. Unchanged work is reusable by construction. Recomputation follows dependency boundaries.
