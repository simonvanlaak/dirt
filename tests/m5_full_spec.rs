use std::io::Write;
use std::path::PathBuf;
use std::process::{Command, Output, Stdio};
use std::sync::atomic::{AtomicU64, Ordering};

static COUNTER: AtomicU64 = AtomicU64::new(0);

fn temp_path(label: &str) -> PathBuf {
    let n = COUNTER.fetch_add(1, Ordering::SeqCst);
    let mut p = std::env::temp_dir();
    p.push(format!("dirt_full_{}_{}_{}", std::process::id(), label, n));
    let _ = std::fs::remove_file(&p);
    p
}

fn run_dirt(db: &PathBuf, args: &[&str], stdin_data: Option<&str>) -> Output {
    let bin = env!("CARGO_BIN_EXE_dirt");
    let mut cmd = Command::new(bin);
    cmd.arg("--db").arg(db).args(args);
    if stdin_data.is_some() {
        cmd.stdin(Stdio::piped());
    }
    cmd.stdout(Stdio::piped()).stderr(Stdio::piped());
    let mut child = cmd.spawn().expect("spawn dirt");
    if let Some(input) = stdin_data {
        child.stdin.as_mut().unwrap().write_all(input.as_bytes()).unwrap();
    }
    child.wait_with_output().unwrap()
}

#[test]
fn m5_effects_provide_secret_host_test_replay_errors_trace_and_merge_gate() {
    let db = temp_path("full.dirt.db");
    let replay_file = temp_path("run.replay");

    assert!(run_dirt(&db, &["init"], None).status.success());
    assert!(run_dirt(&db, &["branch", "create", "feat"], None).status.success());
    assert!(run_dirt(&db, &["branch", "switch", "feat"], None).status.success());

    let batch = r#"
@secret
struct ApiKey { raw: String }

error AuthErr : Unauthenticated { key: ApiKey }

effect Clock {
    fn now() -> U64;
}

layer ClockFixed : Clock {
    fn now() -> U64 { 1000 }
}

fn is_expired(expires_at: U64) -> Bool needs { Clock } {
    Clock.now() > expires_at
}

fn check_key(key: ApiKey, ok: Bool) -> Result<Bool, AuthErr> {
    if ok {
        Result::Ok(true)
    } else {
        Result::Err(AuthErr { key })
    }
}

law expired_before_fixed_clock(t: U64) -> {
    if t < 1000 {
        provide { ClockFixed } { is_expired(t) }
    } else {
        true
    } == true
}

host_test clock_fixed_consistent(tape: Tape) {
    let n = tape.pick(500);
    let exp = provide { ClockFixed } { is_expired(n) };
    assert exp == true;
}
"#;

    let out = run_dirt(
        &db,
        &["tee", "--ns", "App", "--message", "add auth + clock effect"],
        Some(batch),
    );
    assert!(out.status.success(), "{}", String::from_utf8_lossy(&out.stderr));

    // 1. Z3 proves effectful law under ClockFixed with honest `proved_under(ClockFixed)` label!
    let chk = run_dirt(&db, &["check"], None);
    assert!(chk.status.success(), "{}", String::from_utf8_lossy(&chk.stderr));
    let chk_s = String::from_utf8_lossy(&chk.stdout);
    assert!(chk_s.contains("proved_under(App.ClockFixed)"), "got: {}", chk_s);

    // 2. @secret redacts ApiKey inside Error Return Trace!
    let ev = String::from_utf8_lossy(
        &run_dirt(
            &db,
            &["eval", "App.check_key(App.ApiKey { raw: \"sk_live_123\" }, false)"],
            None,
        )
        .stdout,
    )
    .to_string();
    assert!(ev.contains("<redacted>"), "secret leaked: {}", ev);
    assert!(!ev.contains("sk_live_123"), "secret leaked: {}", ev);

    // 3. host_test runs deterministically across Tape trials
    let ht = run_dirt(&db, &["test", "--trials", "16"], None);
    assert!(ht.status.success(), "{}", String::from_utf8_lossy(&ht.stderr));
    assert!(String::from_utf8_lossy(&ht.stdout).contains("App.clock_fixed_consistent,pass,16 trials"));

    // 4. dirt errors prints transitive error tree
    let errs = String::from_utf8_lossy(&run_dirt(&db, &["errors", "App.check_key"], None).stdout).to_string();
    assert!(errs.contains("App.AuthErr,Unauthenticated"));

    // 5. dirt cat --why shows commit message rationale
    let why = String::from_utf8_lossy(&run_dirt(&db, &["cat", "App.is_expired", "--why"], None).stdout).to_string();
    assert!(why.contains("add auth + clock effect"));

    // 6. dirt find --complex ranks by ast_nodes
    let cmp = String::from_utf8_lossy(&run_dirt(&db, &["find", "--complex"], None).stdout).to_string();
    assert!(cmp.contains("complexity["));

    // 7. dirt trace prints TOON execution trace
    let tr = String::from_utf8_lossy(
        &run_dirt(&db, &["trace", "provide { App.ClockFixed } { App.is_expired(500) }"], None).stdout,
    )
    .to_string();
    assert!(tr.contains("trace["));
    assert!(tr.contains("final: true"));

    // 8. Flight recorder: record -> replay against immutable snapshot!
    let rec = run_dirt(
        &db,
        &[
            "record",
            "provide { App.ClockFixed } { App.is_expired(500) }",
            "-o",
            replay_file.to_str().unwrap(),
        ],
        None,
    );
    assert!(rec.status.success(), "{}", String::from_utf8_lossy(&rec.stderr));
    assert!(String::from_utf8_lossy(&rec.stdout).contains("effects: 1"));

    let rep = run_dirt(&db, &["replay", replay_file.to_str().unwrap()], None);
    assert!(rep.status.success(), "{}", String::from_utf8_lossy(&rep.stderr));
    assert!(String::from_utf8_lossy(&rep.stdout).contains("result: true"));

    // 8b. dump --norm outputs De Bruijn normalized AST with codec_ver and hash
    let norm = run_dirt(&db, &["dump", "App.is_expired", "--norm"], None);
    assert!(norm.status.success(), "{}", String::from_utf8_lossy(&norm.stderr));
    let norm_out = String::from_utf8_lossy(&norm.stdout);
    assert!(norm_out.contains("codec_ver:"), "{}", norm_out);
    assert!(norm_out.contains("Var(@"), "{}", norm_out);

    // 9. Proof-gated merge: valid branch merges cleanly; failing law blocks merge!
    assert!(run_dirt(&db, &["propose", "--to", "main"], None).status.success());
    let mg = run_dirt(&db, &["merge", "p1"], None);
    assert!(mg.status.success(), "{}", String::from_utf8_lossy(&mg.stderr));

    // Now add a false law and verify merge to main is BLOCKED!
    assert!(
        run_dirt(
            &db,
            &["tee", "App.broken_law", "--kind", "law"],
            Some("law broken_law(x: U64) -> { x == 999 }\n"),
        )
        .status
        .success()
    );
    assert!(run_dirt(&db, &["propose", "--to", "main"], None).status.success());
    let blocked = run_dirt(&db, &["merge", "p2"], None);
    assert!(!blocked.status.success());
    assert!(String::from_utf8_lossy(&blocked.stderr).contains("error: MergeBlockedByProof"));

    let _ = std::fs::remove_file(&db);
    let _ = std::fs::remove_file(&replay_file);
}
