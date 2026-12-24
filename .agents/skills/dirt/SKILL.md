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
- ZERO COMMENTS (// or /* */ = error); use --msg.
- NO &/&mut/lifetimes/.clone(): Perceus; '+x' to reuse.
- NO .unwrap()/.expect(): match Result/Option or '?'.
- NO bare +-*/ on ints: .wrap_add/.sat_add/.checked_add/.wrap_sub/.sat_sub/.wrap_mul/.wrap_div.
- NO macros/pub/impl/trait/mod/use/async/await/null/return: dot ns; 'for acc = init; i in lo..hi { ... }'; Io.println(f"${x}"); Array::new().push(...).
- Termination: 1st U64 param (rem.sat_sub(1)) + 'if rem == 0', or needs { Diverge }.
- Effects: 'needs { ... }' or 'provide { Real... / BrowserWeb / Mem... } { ... }'.
- Avoid hubs: '@register(Group, "key")' + 'dispatch Group(k, ...) else fb'.
- Topology: 'topology Ns = stream|platform|subsystem|enabling;' (+ '@public').

# DB-First Loop (dirt.db; worktrees auto-share <git-common-dir>/dirt.db)
1. Query:  dirt status|log -n|grep -E|find [--kind|--needs|--ns|--no-tests|--count]|cat|context|deps|callers
2. Branch: dirt branch create|prune <br> | switch <br> (`-b <br>`)
3. Edit:   dirt tee|patch|rm|batch --msg "why" | topology list|set|rm
4. Verify: dirt check [--no-cache] | test [--only T1,T2] | run
5. Merge:  dirt merge [--ours|--theirs] (gates + auto-SemVer + mirror)

# Builtin Effects & Codecs (provide { Real... / BrowserWeb } { ... })
- Io (RealIo): Io.println(s: String) -> Bool
- Fs (RealFs/ScopedFs/MemFs): read_file/write_file/mkdir_all/remove_file/rename/file_size/read_dir->Result<T,FsErr>; exists->Bool
- Http (RealHttp/MemHttp): request(m,url,hdrs,body), request_stream, listen/accept/respond_hdr
- Crypto (RealCrypto): blake3, hmac_sha256_hex/verify, jwt_sign_rs256/verify
- DbPool (RealDbPool): open(url,max)->U64, query/query_params, tx_begin/commit/rollback, migrate, close
- Queue (RealQueue): init, enqueue, claim/claim_lease, reclaim_expired, ack/fail, cron_register/matches, pending_count
- Ops (RealOps): log_json, span_start/end, metric_inc, install_shutdown/is_shutting_down/trigger_shutdown
- Archive (RealArchive): gzip_compress_file/decompress_file, tar_create_gz/extract_gz, zip_extract
- Process (RealProcess): exec(argv,env,clear,cwd,ms,out,err)->I64, run_bin_out/env/stdin, run_to_files
- Yaml (pure): parse_flat->Map<String,String>, get->String
- Web (BrowserWeb): fetch/fetch_with, ws_open/ws_send, push_route/current_route/search, post_message, set_timeout/interval
- JSON: val.to_json()->String; MyStruct::from_json(s: String) -> Result<MyStruct, JsonErr>

# Exit Codes
0=ok 1=usage 2=syntax 3=io/db 4=compile 5=type/cap 6=law/test 7=budget/protected 9=conflict
