# Dirt

> **A programming language optimized for agentic coding** that stores code as queryable data, enforces explicit contracts and structural budgets, and verifies behavior through types, proofs, and executable examples.

100% self-hosted in Dirt — zero Rust, zero Makefile, zero tracked bootstrap C in git. Prebuilt Linux x86_64 binaries and their checksums ship via [GitHub Releases](https://github.com/simonvanlaak/dirt/releases).

## Quick Start

### Install Prebuilt Binary (Linux x86_64)

```bash
curl -fsSL https://raw.githubusercontent.com/simonvanlaak/dirt/main/install.sh | sh
export PATH="${DIRT_INSTALL_DIR:-$HOME/.local/bin}:$PATH"
dirt --version          # Verify installation
dirt guide              # Compiler-checked language & CLI reference
dirt guide skill        # Compact (<4KB) agent skill & EBNF grammar
```

The installer verifies the [release](https://github.com/simonvanlaak/dirt/releases) against `SHA256SUMS` and places `dirt` in `~/.local/bin` or `$DIRT_INSTALL_DIR`. To install the optional agent skill, run `dirt guide skill --install` or `npx skills add simonvanlaak/dirt`.

Database projects need `libsqlite3`. Dirt compiles and proves laws without Clang, GCC, or Z3. Cryptography and TLS come from a [static AWS-LC image](vendor/crypto/README.md) inside the programs that use them. Optional features use Git for mirrors and Git-based bags, `libcurl` for streamed HTTP responses, `libpq` for Postgres, and `libz` for archives.

### Compile a standalone file

In an empty directory, create and run a small program.

```bash
cat > hello.dirt <<'EOF'
fn main() -> u64 {
    provide { RealIo } { if Io.println("Hello, Dirt!") { 0 } else { 1 } }
}
EOF
dirt hello.dirt
./hello.bin
```

Dirt writes `hello.bin` beside `hello.dirt`. To choose the output path, run `dirt hello.dirt my-app`. With `--rc` or `--dump-rc`, omitting the output path inspects reference counting without writing an executable.

### Verify a project in dirt.db

Start in a new directory. Dirt stores the project's definitions and branches in SQLite. This example proves that the result never exceeds the limit and tests what happens when the input is already below it.

```bash
dirt init
dirt switch --create clamp
dirt tee - --msg "Add a bounded clamp" <<'EOF'
fn Math.clamp(x: u64, hi: u64) -> u64 { if x > hi { hi } else { x } }
law Math.clamp_bounded(x: u64, hi: u64) -> { Math.clamp(x, hi) <= hi }
test Math.below_limit() { assert(Math.clamp(3, 5) == 3, "keep 3 below 5") }
fn main() -> u64 { 0 }
EOF
dirt check --gates
dirt test --only Math.below_limit
dirt merge clamp
dirt release log
```

Use a type, refinement, or effect when it can enforce a rule. Write a `law` for a property that must hold for every input and a `test` for a specific example. Tests are hermetic by default. A test that reads real files declares `needs { Fs }` and uses `provide { RealFs }`. See `dirt guide effects` for deterministic alternatives. Existing `host_test` declarations still work.

For property tests with shrinking and replay, differential tests, and finite-state exploration, see [`@dirt/verify`](bags/verify/README.md).

## Capabilities

- **Formal Verification & Types (100% Native, Zero Z3):** Built-in self-hosted QF_LIA + Boolean prover, polynomial ring & inductive manual `proof` kernel, native counterexample finder, refinement types (`type Port = u64 where self >= 1`), exhaustive enum/option/result matching, structural & `sat_sub` termination checking, array-length reasoning, and a merge gate that blocks unproved and vacuous laws and lists edited or removed laws and tests. `dirt proof strength` and `dirt test mutate` audit law strength on demand. See the [verification trial](verification-trial.md).
- **Explicit Capabilities (`needs` / `provide`):** Static effect tracking with swappable real & deterministic in-memory test layers (`Fs`/`ScopedFs`/`MemFs`, `Http`/`RealHttp`/`MemHttp`, `DbPool`/`RealDbPool`, `Queue`/`RealQueue`/`MemQueue`, `Ops`/`RealOps`/`MemOps`, `Async`/`RealAsync`/`MemAsync`, `Arena`/`RealArena`, `Archive`/`RealArchive`, `Crypto`/`RealCrypto`, `Regex`/`RealRegex`, `Process`, `Clock`, `Env`, `Tasks`).
- **Backend & Web Ready:**
  - HTTP/HTTPS server & streaming client (`GET`/`POST`/`PUT`/`PATCH`/`DELETE`, custom headers, chunked decoding, RFC 6455 WebSockets, zero-RAM `Http.request_stream`).
  - Cryptography (`BLAKE3`, `UUIDv4`, RSA SHA-256 signatures, constant-time `HMAC-SHA256`, password hashing). `HS256` & `RS256` JWTs come from [`@dirt/jwt`](bags/jwt/README.md) and AWS request signing from [`@dirt/aws-sigv4`](bags/aws_sigv4/README.md).
  - SQLite & Postgres pooling (`DbPool`), idempotent migrations, `@dirt/db` query builder with formally proved tenant/delete safety, durable job queues & cron (`Queue`), structured JSON logs + W3C `traceparent` OTel spans + graceful `SIGTERM` shutdown (`Ops`).
  - Compiler-derived `Struct.to_json()` / `Struct::from_json()`, pure `Yaml` parser, `Archive` (`gzip`/`tar.gz`/`zip` with path-traversal protection), streaming `Process.run_to_files`, `Vec.map`/`filter`/`fold`, and `dirt build --target ts` typed TypeScript client generation.
- **DB-Native VCS & Supply Chain:** Early-cutoff interface hashing (`dirt diff --contracts`), DAG visibility (`dirt policy vis`), actor/model provenance (`dirt log <def>`, `dirt log --contracts`), hash-bound contract-gated PRs (`dirt pr`), lossless trunk snapshots & instant `dirt db rollback`, hash sync (`dirt remote sync`), and zero-install-script BLAKE3 `.bag` packages (`dirt bag add|check-libs|audit|publish`) with declarative `NATIVE:` system library checks folded into `host_fingerprint`.
- **Agent-Native Tooling:** Built-in LSP (`dirt serve lsp`), Flight Recorder (`dirt trace record|replay|diff`), `dirt serve shovel`, `dirt context --contracts-only`, `dirt guide <@pkg>`, and `dirt run -e <expr>`.

## Repo Layout

- **[AGENTS.md](AGENTS.md)** — Dirt definition and governing axioms.
- **[.agents/skills/dirt/SKILL.md](.agents/skills/dirt/SKILL.md)** — Generated Agent Skill (`dirt guide skill --frontmatter`), auto-discovered in-repo and installable via `npx skills add simonvanlaak/dirt` or `dirt guide skill --install`.
- **[src/](src/)** — GitHub-only 1-to-1 per-namespace mirror of the self-hosted Dirt compiler, verifier, runtime emitter, DB VCS, LSP server, and self-tests (generated ephemerally in `/tmp` on `dirt push` and hidden locally via git sparse-checkout so main checkouts and worktrees stay mirror-free; canonical source is `dirt.db`).
- **[bags/](bags/)** — Optional first-party `@dirt/*` packages ([`@dirt/verify`](bags/verify/README.md), `@dirt/ui`, `@dirt/ui-dev`, `@dirt/cf`, [`@dirt/yaml`](bags/yaml/README.md), [`@dirt/jwt`](bags/jwt/README.md), [`@dirt/aws-sigv4`](bags/aws_sigv4/README.md), [`@dirt/url`](bags/url/README.md), [`@dirt/bench`](bags/bench/README.md)) authored as real Dirt defs in a dedicated `bags/dirt.db` (excluded from `bin/dirt`) and published via `dirt bag publish` as BLAKE3-pinned `.bag` artifacts.
- **[install.sh](install.sh)** — One-line verified installer for Linux `x86_64`.
- **[.github/workflows/ci.yml](.github/workflows/ci.yml)** — Unified CI gate + CD release pipeline (Linux `x86_64`), bootstrapping from the release pinned in `.github/seed`.
