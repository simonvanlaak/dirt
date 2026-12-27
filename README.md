# Dirt

> **A programming language optimized for agentic coding** that stores code as queryable data, enforces explicit contracts and structural budgets, and verifies behavior through formal proofs.

100% self-hosted in Dirt — zero Rust, zero Makefile, zero tracked bootstrap C in git. Prebuilt Linux x86_64 binaries and auditable C99 bootstrap seeds ship via [GitHub Releases](https://github.com/simonvanlaak/dirt/releases).

## Axioms

From [AGENTS.md](AGENTS.md):

1. **Syntax, tooling, and diagnostics optimize for agent priors and established conventions, not human ergonomics.**
2. **Code is canonical, queryable structure, not text files.**
3. **Trust comes from compact, exhaustive proofs, not example tests.**
4. **All effects and capabilities are explicit in contracts; ambient authority is forbidden.**
5. **Structural and dependency budgets are compile errors, not conventions.**
6. **Contract-preserving changes land autonomously; boundary and capability shifts require human approval.**
7. **Builds and verdicts are pure functions of declared inputs and toolchains, never host state.**
8. **The toolchain is self-hosted and minimal, emitting standalone artifacts without a heavy runtime.**
9. **Unchanged work is reusable by construction. Recomputation follows dependency boundaries.**

## Quick Start

### Install Prebuilt Binary (Linux x86_64)

```bash
curl -fsSL https://raw.githubusercontent.com/simonvanlaak/dirt/main/install.sh | sh
dirt --version          # Verify installation
dirt guide              # Compiler-checked language & CLI reference
dirt guide skill        # Compact (<4KB) agent skill & EBNF grammar
dirt guide skill --install # Install global SKILL.md (~/.agents/skills/dirt/SKILL.md)
# Or install the Agent Skill directly from GitHub:
npx skills add simonvanlaak/dirt
```

*(Downloads the latest prebuilt binary from [GitHub Releases](https://github.com/simonvanlaak/dirt/releases), verifies its `SHA256SUMS` digest, and installs to `~/.local/bin/dirt` or `$DIRT_INSTALL_DIR`. Zero `clang`, zero `gcc`, zero `z3` — Dirt compiles directly to native x86_64/arm64/WASM32 and verifies proofs 100% natively. Core runtime prerequisite: `libsqlite3` (for `dirt.db`). Optional feature dependencies: `git` (GitHub mirror push & git-repo bags), `libssl`/`libcrypto` (HTTPS & RS256 Crypto), `libpq` (Postgres), `libz` (Archive).)*

### DB-First Workflow & Auto-SemVer

Code lives in SQLite (`dirt.db`) — `.dirt` mirror files are hidden locally (via git sparse-checkout) and generated ephemerally in `/tmp` only during `dirt push` / `dirt merge`:

```bash
dirt init                              # Initialize dirt.db (seeds version 0.1.0)
dirt branch create feat                # Create an isolated branch from main
export DIRT_BRANCH=feat                # Isolate parallel agents cleanly
dirt tee - --msg "add Math.clamp" <<'EOF'
fn Math.clamp(x: u64, hi: u64) -> u64 { if x > hi { hi } else { x } }
law Math.clamp_bounded(x: u64, hi: u64) -> { Math.clamp(x, hi) <= hi }
EOF
dirt patch Math.clamp - --msg "tweak"  # Surgical hunk patch (+50ms pre-check)
dirt check --strict                    # Native formal proofs + toolchain & mirror guard
dirt check src/ --budgets              # Hardcoded Axiom 5 structural & dependency budgets
dirt test --only selftest_my_fn        # Targeted host_test (def_deps slice)
dirt merge                             # 3-way merge + proof/test/budget gate + auto-SemVer bump + git push
dirt release derive                    # Deterministically regenerate M.x.y from dirt.db snapshots
dirt release log                       # Inspect replayable SemVer history (manual M via `dirt release set`)
```

## Capabilities

- **Formal Verification & Types (100% Native, Zero Z3):** Built-in self-hosted QF_LIA + Boolean prover, polynomial ring & inductive manual `proof` kernel, native counterexample finder, refinement types (`type Port = u64 where self >= 1`), exhaustive enum/option/result matching, structural & `sat_sub` termination checking, array-length reasoning, and `WeakLaw` mutation gating.
- **Explicit Capabilities (`needs` / `provide`):** Static effect tracking with swappable real & deterministic in-memory test layers (`Fs`/`ScopedFs`/`MemFs`, `Http`/`RealHttp`/`MemHttp`, `DbPool`/`RealDbPool`, `Queue`/`RealQueue`/`MemQueue`, `Ops`/`RealOps`/`MemOps`, `Async`/`RealAsync`/`MemAsync`, `Arena`/`RealArena`, `Archive`/`RealArchive`, `Crypto`/`RealCrypto`, `Process`, `Clock`, `Env`, `Tasks`).
- **Backend & Web Ready:**
  - HTTP/HTTPS server & streaming client (`GET`/`POST`/`PUT`/`PATCH`/`DELETE`, custom headers, chunked decoding, RFC 6455 WebSockets, zero-RAM `Http.request_stream`).
  - Cryptography (`BLAKE3`, `UUIDv4`, `HS256` & `RS256` JWTs, constant-time `HMAC-SHA256`, password hashing).
  - SQLite & Postgres pooling (`DbPool`), idempotent migrations, `@dirt/db` query builder with formally proved tenant/delete safety, durable job queues & cron (`Queue`), structured JSON logs + W3C `traceparent` OTel spans + graceful `SIGTERM` shutdown (`Ops`).
  - Compiler-derived `Struct.to_json()` / `Struct::from_json()`, pure `Yaml` parser, `Archive` (`gzip`/`tar.gz`/`zip` with path-traversal protection), streaming `Process.run_to_files`, `Vec.map`/`filter`/`fold`, and `dirt build --target ts` typed TypeScript client generation.
- **DB-Native VCS & Supply Chain:** Early-cutoff interface hashing (`dirt diff --contracts`), DAG visibility (`dirt policy vis`), actor/model provenance (`dirt log <def>`, `dirt log --contracts`), hash-bound contract-gated PRs (`dirt pr`), lossless trunk snapshots & instant `dirt db rollback`, hash sync (`dirt remote sync`), and zero-install-script BLAKE3 `.bag` packages (`dirt bag add|check-libs|audit|publish`) with declarative `NATIVE:` system library checks folded into `host_fingerprint`.
- **Agent-Native Tooling:** Built-in LSP (`dirt serve lsp`), Flight Recorder (`dirt trace record|replay|diff`), `dirt serve shovel`, `dirt context --contracts-only`, `dirt guide <@pkg>`, and `dirt run -e <expr>`.

## Repo Layout

- **[AGENTS.md](AGENTS.md)** — Dirt definition and governing axioms.
- **[.agents/skills/dirt/SKILL.md](.agents/skills/dirt/SKILL.md)** — Generated Agent Skill (`dirt guide skill --frontmatter`), auto-discovered in-repo and installable via `npx skills add simonvanlaak/dirt` or `dirt guide skill --install`.
- **[src/](src/)** — GitHub-only 1-to-1 per-namespace mirror of the self-hosted Dirt compiler, verifier, runtime emitter, DB VCS, LSP server, and self-tests (generated ephemerally in `/tmp` on `dirt push` and hidden locally via git sparse-checkout so main checkouts and worktrees stay mirror-free; canonical source is `dirt.db`).
- **[bags/](bags/)** — Optional first-party `@dirt/*` packages (`@dirt/ui`, `@dirt/ui-dev`, `@dirt/cf`, [`@dirt/yaml`](bags/yaml/README.md), [`@dirt/bench`](bags/bench/README.md)) authored as real Dirt defs in a dedicated `bags/dirt.db` (excluded from `bin/dirt`) and published via `dirt bag publish` as BLAKE3-pinned `.bag` artifacts.
- **[install.sh](install.sh)** — One-line verified installer for Linux `x86_64`.
- **[.github/workflows/ci.yml](.github/workflows/ci.yml)** — Unified CI gate + CD release pipeline (Linux `x86_64`), bootstrapping directly from GitHub Releases.
