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

# 3. Compile and run the 28-case test suite written in Dirt itself (tests/suite.dirt)
make test

# 4. Run GCC AddressSanitizer + LeakSanitizer + UndefinedBehaviorSanitizer
make asan

# Or run everything at once:
make all
```

## Architecture & Repo Layout

- **[src/dirt.dirt](src/dirt.dirt)** — The entire Dirt compiler, semantic/soundness checker, Z3 SMT prover, C99/WASM32 backend, and SQLite DB VCS CLI — written in pure, comment-free, affine-checked, Z3-verified Dirt.
- **[bootstrap/dirt.c](bootstrap/dirt.c)** — Deterministic, bit-identical C99 bootstrap seed generated directly by `src/dirt.dirt` compiling itself (verified on every CI run by `make verify-fixpoint`). After editing `src/dirt.dirt`, run `make promote-seed` to self-compile and update the seed with zero external compiler.
- **[tests/suite.dirt](tests/suite.dirt)** — End-to-end verification suite written in Dirt and compiled/executed by `./bin/dirt`.
- **[Makefile](Makefile)** & **[.github/workflows/ci.yml](.github/workflows/ci.yml)** — Zero-Rust build, fixpoint check, Dirt test suite, and ASan+LSan+UBSan gate.

*(The original Stage 0–4 Rust bootstrap compiler is preserved in git history at commit `0f3cea7`.)*

## What the Self-Hosted Compiler Enforces

- **Zero code comments:** `//` and `/* */` are lex-time errors (`CommentsForbidden`).
- **Soundness checks:** return/branch/operator type checking (`TypeMismatch`), affine move checking (`AffineMoveError`), unsigned `sat_sub(k >= 1)` termination checking (`NonTerminatingRecursion`), strict generic collection typing (`Array<T>`, `Map<K, V>`), match exhaustiveness (`NonExhaustiveMatch`), and closed-law rejection (`ClosedLaw`).
- **Static capabilities & pure layers:** `needs { ... }` / `provide { ... }` checked statically (`MissingCapability`), with pure `layer`s compiled to C99 and lowered to Z3, and host I/O fenced in `extern layer`s (`RealFs`, `RealProcess`, `RealSqlite`, `RealArgs`, `RealIo`).
- **Live Z3 SMT proving:** every `law` is lowered to SMT-LIB2 and verified via shell-free `fork`/`execlp("z3", "-T:1", ...)` (`LawFalsified` exits `6`).
- **SQLite DB-native VCS CLI:** `dirt init`, `branch`, protected-`main` `tee`/`mv`/`rm`, `ls`, `cat`, `diff`, `log`, read-only `sql`, `dump`, `guide`, `check` (persisting Z3 verdicts), proof-gated `merge`, `build` (native ELF), and `build-wasm` (`--target=wasm32` `@export`).
