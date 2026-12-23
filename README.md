# Dirt

> **100% Self-Hosted, Zero-Rust, Formally Verified, DB-Native Programming Language** (`dirtlang.org`, `dirtlang.dev`, `github.com/dirt-lang`)

Dirt combines **Bend 2**'s affine ownership & termination discipline, **Z3** SMT auto-proving, **Blood**'s static capabilities (`needs`/`provide`), and **Unison**'s content-addressed DB storage into a self-hosted compiler written entirely in Dirt ([src/dirt.dirt](src/dirt.dirt)) — compiling to lean native ELF binaries and WASM32 (`@export`) modules with **zero Rust required**.

See [SPEC.md](SPEC.md) for the language specification and axioms.

## Quick Start (Zero Rust!)

Prerequisites: `clang`, `lld`, `z3`, `libsqlite3.so.0` (and `gcc` for ASan/UBSan).

```bash
# 1. Bootstrap bin/dirt from bootstrap/dirt.c -> compiles src/dirt.dirt (proving all laws via Z3)
make bootstrap

# 2. Verify 3-stage bit-for-bit fixpoint (bootstrap/dirt.c == stage2.c == stage3.c, identical ELF hashes)
make verify-fixpoint

# 3. Compile and run the 67-case test suite written in Dirt itself (tests/suite.dirt)
make test

# 4. Run GCC AddressSanitizer + LeakSanitizer + UndefinedBehaviorSanitizer
make asan

# 5. Initialize local Dirt VCS database (dirt.db) with auto-mirror to GitHub on `dirt merge`
make db-init

# Or run full local verification at once:
make all
```

## Dirt-VCS-First Workflow (Built-in CI Gate + Automatic Git Backup)

Dirt uses its own SQLite VCS (`dirt.db`) as the primary CI gate — no GitHub Actions required:

1. `main` in `dirt.db` is structurally protected (`ProtectedBranch`).
2. Edits happen on feature branches (`dirt tee-batch dirt.db feat ...` or `dirt tee ...`).
3. `dirt merge dirt.db feat` runs the full type, affine, termination, capability, and Z3 proof gate (`UnverifiedMerge` blocks unverified code).
4. Once `main` is verified & merged, if a Git mirror is configured (`dirt mirror dirt.db src/dirt.dirt origin main`), `dirt merge` automatically exports `main` to `src/dirt.dirt`, creates a Git commit, and pushes `origin/main` as a GitHub backup (use `--no-push` for offline/local merges, and `dirt push dirt.db` to sync later).

## Architecture & Repo Layout

- **[src/dirt.dirt](src/dirt.dirt)** — The entire Dirt compiler, semantic/soundness checker, Z3 SMT prover, `WeakLaw` mutation gate, C99/WASM32 backend (with `goto _tco;` tail-call loops & eager RC release), SQLite DB VCS CLI (with automatic Git backup mirror on `merge`), and native JSON-RPC 2.0 MCP server — written in pure, comment-free, affine-checked, Z3-verified Dirt.
- **[bootstrap/dirt.c](bootstrap/dirt.c)** — Deterministic, bit-identical C99 bootstrap seed generated directly by `src/dirt.dirt` compiling itself (`make verify-fixpoint`). After editing `src/dirt.dirt`, run `make promote-seed` to self-compile and update the seed with zero external compiler.
- **[tests/suite.dirt](tests/suite.dirt)** — 62-case end-to-end verification suite written in Dirt and compiled/executed by `./bin/dirt`.
- **[Makefile](Makefile)** — Zero-Rust build, 3-stage fixpoint check, Dirt test suite, ASan+LSan+UBSan gate, and `make db-init` Dirt VCS setup.

*(The original Stage 0–4 Rust bootstrap compiler is preserved in git history at commit `0f3cea7`.)*

## What the Self-Hosted Compiler Enforces & Supports

- **Zero code comments & line/col diagnostics:** `//` and `/* */` are lex-time errors (`CommentsForbidden`); all diagnostics report `at <line>:<col>` spans and actionable `hint:` guidance.
- **Soundness checks:** return/branch/operator type checking (`TypeMismatch`), affine move checking (`AffineMoveError`), unsigned `sat_sub(k >= 1)` termination checking (`NonTerminatingRecursion`), strict generic collection typing (`Array<T>`, `Map<K, V>`), match exhaustiveness (`NonExhaustiveMatch`), shadow-safe C99/Z3 local binding resolution, closed-law rejection (`ClosedLaw`), and `DroppedResult` rejection.
- **Algebraic types & error handling:** `error Name : Root { ... }`, monomorphized `Result<T, E>` and `Option<T>`, payload-bearing `enum`s with pattern destructuring, and postfix `?` early returns with automatic LIFO `provide` effect-pointer unwinding.
- **O(1)-stack tail calls & eager RC:** C99 tail-call-to-loop optimization (`goto _tco;`), Perceus in-place reuse counters, and eager scope-exit `dirt_rc_release` (0 ASan/LSan/UBSan errors or leaks).
- **Static capabilities & pure layers:** `needs { ... }` / `provide { ... }` checked statically (`MissingCapability`), with pure `layer`s compiled to C99 and lowered to Z3, and host I/O fenced in `extern layer`s (`RealFs`, `RealProcess`, `RealSqlite`, `RealArgs`, `RealIo`).
- **Live Z3 SMT proving & `WeakLaw` mutation gate:** every `law` (including recursive pure functions via `define-fun-rec`) is lowered to SMT-LIB2, hash-cached (`law_cached`) in SQLite `verdicts`, and verified via shell-free `fork`/`execlp("z3", "-T:1", ...)`. `dirt mutate <db> <branch> <fn>` swaps function branches and verifies Z3 kills the mutant (rejecting tautological laws with `WeakLaw`).
- **Per-definition SQLite DB VCS & native MCP server:** `dirt init`, `branch`, protected-`main` `tee`/`tee-batch` (splitting files into per-definition rows + `def_deps` DAG), `deps` & `callers` (recursive CTE blast-radius queries), `ls`, `cat`, `mv`, `rm`, `diff`, `log`, read-only `sql`, `dump`, `guide`, `check`, `mutate`, proof-gated `merge`, `build` (native ELF), `build-wasm` (`--target=wasm32` `@export`), and native `dirt mcp <db>` JSON-RPC 2.0 server (`dirt_ls`, `dirt_cat`, `dirt_deps`, `dirt_callers`, `dirt_check`, `dirt_sql`).
