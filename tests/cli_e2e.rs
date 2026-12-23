use std::io::Write;
use std::path::PathBuf;
use std::process::{Command, Output, Stdio};
use std::sync::atomic::{AtomicU64, Ordering};

static COUNTER: AtomicU64 = AtomicU64::new(0);

fn temp_db(label: &str) -> PathBuf {
    let n = COUNTER.fetch_add(1, Ordering::SeqCst);
    let mut p = std::env::temp_dir();
    p.push(format!("dirt_e2e_{}_{}_{}.dirt.db", std::process::id(), label, n));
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
        child
            .stdin
            .as_mut()
            .unwrap()
            .write_all(input.as_bytes())
            .expect("write stdin");
    }
    child.wait_with_output().expect("wait dirt")
}

#[test]
fn e2e_branch_propose_merge_lifecycle() {
    let db = temp_db("lifecycle");

    let out = run_dirt(&db, &["init"], None);
    assert!(out.status.success(), "{}", String::from_utf8_lossy(&out.stderr));
    assert!(String::from_utf8_lossy(&out.stdout).contains("status: initialized"));

    // Must work on a feature branch (main is protected)
    assert!(run_dirt(&db, &["branch", "create", "agent/init"], None).status.success());
    assert!(run_dirt(&db, &["branch", "switch", "agent/init"], None).status.success());

    // Insert a pure fn and an effectful fn (unsorted needs -> canonicalized)
    let out = run_dirt(
        &db,
        &["tee", "Parser.lex", "--kind", "fn", "--message", "add initial lexer"],
        Some("fn lex(s: String) -> U64 { 1 }\n"),
    );
    assert!(out.status.success(), "{}", String::from_utf8_lossy(&out.stderr));
    let stdout = String::from_utf8_lossy(&out.stdout);
    assert!(stdout.contains("ver: v1"));
    assert!(stdout.contains("snapshot: s"));
    assert!(stdout.contains("changed: true"));

    let out = run_dirt(
        &db,
        &["tee", "Config.load_port", "--kind", "fn", "--needs", "Fs, Clock"],
        Some("fn load_port(url: String) -> String { \"http://localhost\" }\n"),
    );
    assert!(out.status.success(), "{}", String::from_utf8_lossy(&out.stderr));

    // ls shows TOON table with sorted effects
    let ls_out = String::from_utf8_lossy(&run_dirt(&db, &["ls"], None).stdout).to_string();
    assert!(ls_out.contains("defs[2]{name,kind,ver,effects,status}:"));
    assert!(ls_out.contains("Config.load_port,fn,v1,\"Clock,Fs\",unchecked"));
    assert!(ls_out.contains("Parser.lex,fn,v1,-,unchecked"));

    // Duplicate detection via identical BLAKE3 hash
    assert!(
        run_dirt(
            &db,
            &["tee", "Parser.lex_copy", "--kind", "fn"],
            Some("fn lex(s: String) -> U64 { 1 }\n"),
        )
        .status
        .success()
    );
    let dup_out = String::from_utf8_lossy(&run_dirt(&db, &["find", "--dup"], None).stdout).to_string();
    assert!(dup_out.contains("duplicates[2]{def_id,name,kind,ver}:"));
    assert!(dup_out.contains("Parser.lex"));
    assert!(dup_out.contains("Parser.lex_copy"));

    // O(1) mv keeps exact same hash and 0 re-proofs
    let hash_before = String::from_utf8_lossy(&run_dirt(&db, &["cat", "Parser.lex", "--hash"], None).stdout).to_string();
    let mv_out = run_dirt(&db, &["mv", "Parser.lex", "Parser.tokenize"], None);
    assert!(mv_out.status.success());
    assert!(String::from_utf8_lossy(&mv_out.stdout).contains("reproofs_needed: 0"));
    let hash_after = String::from_utf8_lossy(&run_dirt(&db, &["cat", "Parser.tokenize", "--hash"], None).stdout).to_string();
    assert_eq!(hash_before, hash_after);

    // Law & proof share exact same name (3A1), disambiguated with --kind
    assert!(
        run_dirt(
            &db,
            &["tee", "Math.add_zero", "--kind", "law"],
            Some("law add_zero(a: Nat) -> { a == a }\n"),
        )
        .status
        .success()
    );
    assert!(
        run_dirt(
            &db,
            &["tee", "Math.add_zero", "--kind", "proof"],
            Some("proof add_zero(a: Nat) { {==} }\n"),
        )
        .status
        .success()
    );
    let amb = run_dirt(&db, &["cat", "Math.add_zero"], None);
    assert!(!amb.status.success());
    assert!(String::from_utf8_lossy(&amb.stderr).contains("error: AmbiguousName"));

    let law_cat = run_dirt(&db, &["cat", "Math.add_zero", "--kind", "law"], None);
    assert!(law_cat.status.success());
    assert!(String::from_utf8_lossy(&law_cat.stdout).contains("law add_zero"));

    // Propose & merge to main
    let prop = run_dirt(&db, &["propose", "--to", "main"], None);
    assert!(prop.status.success(), "{}", String::from_utf8_lossy(&prop.stderr));
    assert!(String::from_utf8_lossy(&prop.stdout).contains("proposal: p1"));

    let merged = run_dirt(&db, &["merge", "p1"], None);
    assert!(merged.status.success(), "{}", String::from_utf8_lossy(&merged.stderr));
    assert!(String::from_utf8_lossy(&merged.stdout).contains("merged: p1"));

    // Parallel branches auto-merge cleanly on disjoint defs
    assert!(run_dirt(&db, &["branch", "switch", "main"], None).status.success());
    assert!(run_dirt(&db, &["branch", "create", "agent/a"], None).status.success());
    assert!(run_dirt(&db, &["branch", "create", "agent/b"], None).status.success());

    assert!(run_dirt(&db, &["branch", "switch", "agent/a"], None).status.success());
    assert!(
        run_dirt(
            &db,
            &["tee", "Parser.tokenize", "--kind", "fn"],
            Some("fn tokenize(s: String) -> U64 { 2 }\n"),
        )
        .status
        .success()
    );
    let p_a = run_dirt(&db, &["propose", "--to", "main"], None);
    assert!(p_a.status.success());
    assert!(run_dirt(&db, &["merge", "p2"], None).status.success());

    assert!(run_dirt(&db, &["branch", "switch", "agent/b"], None).status.success());
    assert!(
        run_dirt(
            &db,
            &["tee", "Config.timeout", "--kind", "fn"],
            Some("fn timeout() -> U64 { 5000 }\n"),
        )
        .status
        .success()
    );
    let p_b = run_dirt(&db, &["propose", "--to", "main"], None);
    assert!(p_b.status.success());
    assert!(run_dirt(&db, &["merge", "p3"], None).status.success());

    // main now has both agent/a and agent/b changes
    assert!(run_dirt(&db, &["branch", "switch", "main"], None).status.success());
    let main_ls = String::from_utf8_lossy(&run_dirt(&db, &["ls"], None).stdout).to_string();
    assert!(main_ls.contains("Parser.tokenize,fn,v2"));
    assert!(main_ls.contains("Config.timeout,fn,v1"));

    // Historical cat @v1 works along branch ancestry
    let v1_out = String::from_utf8_lossy(&run_dirt(&db, &["cat", "Parser.tokenize@v1"], None).stdout).to_string();
    assert!(v1_out.contains("{ 1 }"));

    // Read-only SQL works
    let sql_out = String::from_utf8_lossy(
        &run_dirt(&db, &["sql", "SELECT COUNT(*) AS n FROM proposals WHERE status = 'merged'"], None).stdout,
    )
    .to_string();
    assert!(sql_out.contains("rows[1]{n}:"));
    assert!(sql_out.contains("  3"));

    // Log shows commit messages
    let log_out = String::from_utf8_lossy(&run_dirt(&db, &["log", "main"], None).stdout).to_string();
    assert!(log_out.contains("merge p3"));

    // Guide renders cleanly
    let guide_out = String::from_utf8_lossy(&run_dirt(&db, &["guide"], None).stdout).to_string();
    assert!(guide_out.contains("casing[4]{rule,applies_to,examples}:"));

    let _ = std::fs::remove_file(&db);
}

#[test]
fn must_fail_protects_main_sql_comments_and_casing() {
    let db = temp_db("must_fail");
    assert!(run_dirt(&db, &["init"], None).status.success());

    // Direct tee on main rejected (BranchProtected)
    let out = run_dirt(
        &db,
        &["tee", "Parser.lex", "--kind", "fn"],
        Some("fn lex() -> U64 { 1 }\n"),
    );
    assert!(!out.status.success());
    assert!(String::from_utf8_lossy(&out.stderr).contains("error: BranchProtected"));

    // Read-only SQL rejects writes
    let out = run_dirt(&db, &["sql", "DELETE FROM branches"], None);
    assert!(!out.status.success());
    assert!(String::from_utf8_lossy(&out.stderr).contains("error: DbError"));

    // Switch to a feature branch to test syntax/casing rejections
    assert!(run_dirt(&db, &["branch", "create", "agent/test"], None).status.success());
    assert!(run_dirt(&db, &["branch", "switch", "agent/test"], None).status.success());

    let out = run_dirt(
        &db,
        &["tee", "Parser.lex", "--kind", "fn"],
        Some("fn lex() -> U64 { // nope\n 1 }\n"),
    );
    assert!(!out.status.success());
    assert!(String::from_utf8_lossy(&out.stderr).contains("error: CommentsForbidden"));

    let out = run_dirt(
        &db,
        &["tee", "Parser.lex", "--kind", "fn"],
        Some("fn lex() -> U64 { /* nope */ 1 }\n"),
    );
    assert!(!out.status.success());
    assert!(String::from_utf8_lossy(&out.stderr).contains("error: CommentsForbidden"));

    let out = run_dirt(
        &db,
        &["tee", "Parser.badFn", "--kind", "fn"],
        Some("fn badFn() -> U64 { 1 }\n"),
    );
    assert!(!out.status.success());
    assert!(String::from_utf8_lossy(&out.stderr).contains("error: InvalidCasing"));

    let out = run_dirt(
        &db,
        &["tee", "Parser.bad_struct", "--kind", "struct"],
        Some("struct bad_struct { x: U64 }\n"),
    );
    assert!(!out.status.success());
    assert!(String::from_utf8_lossy(&out.stderr).contains("error: InvalidCasing"));

    let _ = std::fs::remove_file(&db);
}
