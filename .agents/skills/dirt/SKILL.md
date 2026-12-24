---
name: dirt
description: >-
  Work with Dirt codebases and dirt.db. Use whenever reading, searching,
  editing, checking, testing, or explaining Dirt code, even for read-only
  questions.
---
<!-- generated: edit Cli.Tools.dirt_skill_text in dirt.db -->

# Dirt Grammar (EBNF)
program   := decl*
decl      := fn_decl | law_decl | host_test | struct_decl | enum_decl | error_decl | effect_decl | layer_decl | const_decl | type_decl
fn_decl   := 'fn' QIdent generics? '(' params ')' '->' type needs? block
law_decl  := 'law' QIdent '(' params ')' '->' '{' expr '}' ('proof' block)? ; host_test := 'host_test' QIdent '()' block
data_decl := ('struct'|'enum'|'error') Ident generics? '{' fields '}' ; effect_decl := 'effect' Ident '{' sig* '}' ; layer_decl := 'extern'? 'layer' Ident 'for' Ident '{' fn_decl* '}'
type      := 'U8'|'U32'|'U64'|'I64'|'F64'|'Bool'|'String'|'Unit'|'Bytes'|'StrBuf'|'Array<'T'>'|'Map<'K','V'>'|'Option<'T'>'|'Result<'T','E'>'|'('A','B')'|Ident
expr      := 'let' '+'? Ident '=' e ';' e | 'if' e block ('else' block)? | 'match' e '{' arms '}' | 'provide' '{' Ident '}' block | 'while' e block | '?' Ident | e '?' | e '.' Ident args? | e op e | Lit | r"..." | f"...${e}..." | QIdent args?

# Examples
fn clamp_add(x: U8, y: U8) -> U8 { x.sat_add(y) }
law clamp_monotone(x: U8, y: U8) -> { clamp_add(x, y) >= x }
error Bad { code: U64 }
fn pos(x: U64) -> Result<U64, Bad> { let +v = if x == 0 { Result::Err(Bad { code: 1 }) } else { Result::Ok(x) }?; Result::Ok(v.wrap_add(1)) }
effect Clock { fn now() -> U64; } ; layer FixedClock for Clock { fn now() -> U64 { 42 } }
law ts_42(x: U8) -> { provide { FixedClock } { Clock.now() } == 42 }
@register(HttpRoute, "GET /health") fn Api.health() -> String { "ok" }
fn handle(r: String) -> String { dispatch HttpRoute(r) else "404" }

# NOT Rust / NOT TypeScript
- ZERO COMMENTS (// or /* */ = error); rationale goes in --msg.
- NO &/&mut/lifetimes/.clone(): Perceus values; reusable bindings '+x'.
- NO .unwrap()/.expect(): match Result/Option or propagate '?'.
- NO bare +-*/ on ints: .wrap_add/.sat_add/.checked_add/.wrap_sub/.sat_sub/.wrap_mul/.wrap_div.
- NO macros/pub/impl/trait/mod/use/async/await/null/return/for: dot namespaces; Io.println(f"${x}"); Array::new().push(...).
- Recursion must terminate: decreasing 1st U64 param (rem.sat_sub(1)) + 'if rem == 0', or needs { Diverge }.
- Explicit effects: 'needs { ... }' or 'provide { Real... / BrowserWeb / Mem... } { ... }'.
- Avoid central string if/else hubs: use '@register(Group, "key")' + 'dispatch Group(k, ...) else fb' (routes: HttpRoute, jobs: Job).

# DB-First Loop (dirt.db only; worktrees auto-share <git-common-dir>/dirt.db — branch persists per checkout)
1. Query:  dirt status | log | grep <pat> | find [--kind|--needs|--ns] | cat <def> | context <def> [--contracts-only] | deps|callers <def>
2. Branch: dirt branch create <br> | dirt switch <br> (persists per checkout; use `dirt -b <br> <cmd>` for one-off cross-branch calls)
3. Edit:   dirt tee --msg "why" | dirt patch <def> - --msg "why" | dirt batch --msg "why"
4. Verify: dirt check (types + native prover + budgets + cached host_tests) | dirt run
5. Merge:  dirt merge [--ours|--theirs] (fail-fast gates + commutative merge + auto-SemVer + mirror)

# Builtin Effects & Codecs (provide { Real... / BrowserWeb } { ... })
- Io (RealIo): Io.println(s: String) -> Bool
- Fs (RealFs/ScopedFs/MemFs): read_file, write_file, exists, mkdir_all, remove_file, rename, file_size, read_dir
- Http (RealHttp/MemHttp): request(m,url,hdrs,body), request_stream(m,url,hdrs,in,out), listen/accept/respond_hdr
- Crypto (RealCrypto): blake3, hmac_sha256_hex, hmac_sha256_verify, jwt_sign_rs256, jwt_verify_rs256
- DbPool (RealDbPool): open(url,max)->U64, query/query_params, tx_begin/commit/rollback, migrate, close
- Queue (RealQueue): init, enqueue->U64, claim/claim_lease, reclaim_expired, ack/fail, cron_register/matches, pending_count
- Ops (RealOps): log_json, span_start/end, metric_inc, install_shutdown/is_shutting_down/trigger_shutdown
- Archive (RealArchive): gzip_compress_file/gzip_decompress_file, tar_create_gz, tar_extract_gz, zip_extract
- Process (RealProcess): exec(argv,env,clear,cwd,ms,out,err)->I64, run_bin_out/env/stdin, run_to_files
- Yaml (pure): Yaml.parse_flat(src)->Map<String,String>, Yaml.get(src,key)->String
- Web (BrowserWeb): fetch/fetch_with, ws_open/ws_send, push_route/current_route/search, post_message, set_timeout/interval, clear_timer
- JSON (plain structs): val.to_json() -> String; MyStruct::from_json(s: String) -> Result<MyStruct, JsonErr>

# Exit Codes
0=ok 1=usage 2=syntax 3=io/db 4=compile 5=type/cap 6=law/test 7=protected/budget/toolchain 9=merge-conflict
