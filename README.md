# Dirt

> **MVP Hypothesis:** A definition-addressed, agent-first language combining **Bend 2**'s formal verification, **Z3** SMT automation, **Blood**'s static capabilities & mutation gates, and **Unison**'s content-addressed DB storage — targeting lean native & WASM modules (`@export`) that embed directly into existing apps.

See [SPEC.md](SPEC.md) for the full specification, working axioms, and MVP roadmap.

## MVP Goal (Vertical Slice First)

Instead of building a full general-purpose language + self-hosting compiler upfront, Dirt's MVP targets **one real stateful backend component** (e.g. a Plow job/credit state machine `transition(state, event) -> Result<State, TransitionError>`):

1. Store and query definitions as content-addressed ASTs in **SQLite** (`.dirt.db`) with deterministic **`dirt export` / `dirt import`** text round-tripping from M2.
2. Verify `law`s via **50ms falsifier → Z3 auto-prover (1s timeout) → manual `proof` fallback**, plus automatic **mutation gates** (`WeakLaw`) to ensure laws actually catch bugs.
3. Compile to lean **native C & WASM** via `clang` with **`@export`** so existing TypeScript/Rust apps can embed verified Dirt cores immediately.
4. Benchmark coding agents maintaining that component through real requirement changes vs. TypeScript/Rust + tests before investing in post-MVP features (Perceus reuse, Postgres multi-agent sync, `Tasks` concurrency, flight recorder, self-hosting).

## Key Design Decisions

- **Rust-familiar surface syntax** (`fn`, `struct`, `enum`, `match`, `if/else` desugaring to `match`, `?`) + `law`, `proof`, `needs`, `provide`, `error`, `?hole`, `host_test`, `@export`.
- **Zero code comments** (`//`, `/* */` banned); *"why"* rationale lives in commit messages (`snapshots.message`, surfaced via `dirt log` / `dirt cat --why`).
- **Static capabilities (`needs` / `provide`)** + adversarial pure models (`PureDb`, `PureMemFs`) with honest verification labels (`proved(z3)`, `proved(manual)`, `proved_under(PureDb)`).
- **Structured errors & Error Return Traces:** No bare `String` errors; canonical root kinds + reusable error unions + compiler-attached `(def, ver, node, args)` traces with `@secret` redaction.
- **Agent-native CLI:** Linux (`ls`, `cat`, `tee`, `mv`, `rm`, `find`, `tree`), Git (`branch`, `diff`, `log`, `propose`, `merge`), and read-only `sql` verbs with token-efficient **TOON/YAML** output and hidden `BLAKE3` hashes.

## Status

- **All Stages (Stage 0 → Stage 4) + 3-Stage Self-Hosting Bootstrap Verified (`cargo test` 17/17 passing, 0 warnings, `cargo build --release` green):**
  - **Self-Hosting Compiler (`selfhost/dirtc.dirt`):** Escape-aware lexer, declaration/symbol collector, Pratt expression parser + full C99 codegen, POSIX runtime emitter, shell-free `fork`/`execlp("clang", ...)` runner, and Z3-verified laws written in Dirt. Verified across a **3-stage bootstrap fixpoint** ([tests/stage2_real_selfhost_bootstrap.rs](tests/stage2_real_selfhost_bootstrap.rs)): `stage1` (Rust-built) compiles `dirtc.dirt` → `stage2`, `stage2` compiles `dirtc.dirt` → `stage3`, with **bit-for-bit identical C99 (`stage2.c == stage3.c`) and identical native ELF `BLAKE3` hashes (`blake3(stage2) == blake3(stage3)`)**.
  - **Stage 0 (MVP):** SQLite DB VCS, protected `main` (`branch` → `propose [--refactor]` → proof-gated `merge`), Linux/Git/read-only SQL CLI, Rust surface syntax (no comments), canonical binary AST (`BLAKE3`, `CODEC_VERSION = 2`), hygienic Z3 auto-prover + `WeakLaw` mutation gate, reference interpreter (`eval`/`trace`, `?` early return, Error Return Traces, `@secret` taint & redaction), C99/WASM `@export`, `host_test` + `Tape`, strict typed `record`/`replay`/`diff-run`, `.dirt.bundle` sync.
  - **Stage 1–4:** Unified resolved Core IR ([src/core_ir.rs](src/core_ir.rs), `dirt dump --ir`), typed S-expr builder ([src/sexpr.rs](src/sexpr.rs)), generics, `Box<T>`, `Array<T>`, `Map<K, V>`, `Bytes`, `String` ops, reusable `let +x`, well-founded `sat_sub` termination, fenced `extern layer` (`RealFs`, `RealClock`, `RealEnv`, `RealProcess`, `RealArgs`, `RealIo`), `Tasks.Deterministic` simulator ([src/tasks.rs](src/tasks.rs)), `Rewrite` + Z3 `define-fun-rec`, Perceus in-place reuse, cumulative `@budget(N)`, `dirt sync`, `dirt diff --pr`, live `dirt lsp`/`dirt mcp` ([src/lsp_mcp.rs](src/lsp_mcp.rs)), and capability-audited `dirt pkg publish`/`install` ([src/pkg.rs](src/pkg.rs)).
  - **Audited 4 times by GPT-6.3 Astra (High):** All P0/P1 findings across M2–M3, Final Stage 0, Stage 1–4, and 3-Stage Self-Hosting audits are fixed and regression-tested.

## Identity

- **Name:** **Dirt** (permanent name locked in; `dirtlang.org`, `dirtlang.dev`, `github.com/dirt-lang`).
