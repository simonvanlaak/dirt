use std::io::Write;
use std::path::PathBuf;
use std::process::{Command, Output, Stdio};
use std::sync::atomic::{AtomicU64, Ordering};

static COUNTER: AtomicU64 = AtomicU64::new(0);

fn temp_path(label: &str) -> PathBuf {
    let n = COUNTER.fetch_add(1, Ordering::SeqCst);
    let mut p = std::env::temp_dir();
    p.push(format!("dirt_m2_{}_{}_{}", std::process::id(), label, n));
    let _ = std::fs::remove_file(&p);
    let _ = std::fs::remove_dir_all(&p);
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
fn m2_canonical_hash_alpha_equiv_tree_propagate_and_export_import() {
    let db1 = temp_path("db1.dirt.db");
    let db2 = temp_path("db2.dirt.db");
    let mirror = temp_path("mirror");

    assert!(run_dirt(&db1, &["init"], None).status.success());
    assert!(run_dirt(&db1, &["branch", "create", "dev"], None).status.success());
    assert!(run_dirt(&db1, &["branch", "switch", "dev"], None).status.success());

    // Alpha-equivalence: renaming local param `a` -> `x` produces IDENTICAL BLAKE3 hash!
    assert!(
        run_dirt(
            &db1,
            &["tee", "Math.id_a", "--kind", "fn"],
            Some("fn id_a(a: U64) -> U64 { a }\n"),
        )
        .status
        .success()
    );
    assert!(
        run_dirt(
            &db1,
            &["tee", "Math.id_x", "--kind", "fn"],
            Some("fn id_x(x: U64) -> U64 { x }\n"),
        )
        .status
        .success()
    );
    let dup = String::from_utf8_lossy(&run_dirt(&db1, &["find", "--dup"], None).stdout).to_string();
    assert!(dup.contains("Math.id_a"));
    assert!(dup.contains("Math.id_x"));

    // if/else desugars to Match in AST dump!
    let out = run_dirt(
        &db1,
        &["tee", "Math.pick", "--kind", "fn"],
        Some("fn pick(cond: Bool, a: U64, b: U64) -> U64 { if cond { Math.id_a(a) } else { b } }\n"),
    );
    assert!(out.status.success(), "{}", String::from_utf8_lossy(&out.stderr));

    let ast_dump = String::from_utf8_lossy(&run_dirt(&db1, &["dump", "Math.pick", "--ast"], None).stdout).to_string();
    assert!(ast_dump.contains("Match(2 arms)"));

    // Reverse dependency tree finds Math.pick depending on Math.id_a
    let rev = String::from_utf8_lossy(&run_dirt(&db1, &["tree", "Math.id_a", "--reverse"], None).stdout).to_string();
    assert!(rev.contains("1,Math.pick,fn"));

    // Editing Math.id_a auto-propagates to Math.pick!
    let prop = run_dirt(
        &db1,
        &["tee", "Math.id_a", "--kind", "fn"],
        Some("fn id_a(a: U64) -> U64 { a.wrap_add(1) }\n"),
    );
    assert!(prop.status.success());
    assert!(String::from_utf8_lossy(&prop.stdout).contains("propagated: 1"));

    // Merge to main, export to deterministic mirror, import into fresh db2 -> IDENTICAL hashes!
    assert!(run_dirt(&db1, &["propose", "--to", "main"], None).status.success());
    assert!(run_dirt(&db1, &["merge", "p1"], None).status.success());

    let exp = run_dirt(&db1, &["export", "--branch", "main", "--out", mirror.to_str().unwrap()], None);
    assert!(exp.status.success(), "{}", String::from_utf8_lossy(&exp.stderr));
    assert!(mirror.join("Math/pick.fn.dirt").exists());

    assert!(run_dirt(&db2, &["init"], None).status.success());
    assert!(run_dirt(&db2, &["branch", "create", "imp"], None).status.success());
    assert!(run_dirt(&db2, &["branch", "switch", "imp"], None).status.success());
    let imp = run_dirt(&db2, &["import", mirror.to_str().unwrap()], None);
    assert!(imp.status.success(), "{}", String::from_utf8_lossy(&imp.stderr));

    let h1 = String::from_utf8_lossy(&run_dirt(&db1, &["cat", "Math.pick", "--hash"], None).stdout).to_string();
    let h2 = String::from_utf8_lossy(&run_dirt(&db2, &["cat", "Math.pick", "--hash"], None).stdout).to_string();
    assert_eq!(h1, h2, "export -> import must preserve exact BLAKE3 hashes");

    let _ = std::fs::remove_file(&db1);
    let _ = std::fs::remove_file(&db2);
    let _ = std::fs::remove_dir_all(&mirror);
}

#[test]
fn m2_must_fail_closed_law_and_string_error() {
    let db = temp_path("must_fail.dirt.db");
    assert!(run_dirt(&db, &["init"], None).status.success());
    assert!(run_dirt(&db, &["branch", "create", "dev"], None).status.success());
    assert!(run_dirt(&db, &["branch", "switch", "dev"], None).status.success());

    // Closed law with 0 parameters rejected (Axiom A2)
    let out = run_dirt(
        &db,
        &["tee", "Math.unit_test_disguised", "--kind", "law"],
        Some("law unit_test_disguised() -> { 1 == 1 }\n"),
    );
    assert!(!out.status.success());
    assert!(String::from_utf8_lossy(&out.stderr).contains("error: ClosedLawForbidden"));

    // Error with bare `msg: String` rejected (Axiom A4)
    let out = run_dirt(
        &db,
        &["tee", "App.VagueErr", "--kind", "error"],
        Some("error VagueErr : InvalidInput { msg: String }\n"),
    );
    assert!(!out.status.success());
    assert!(String::from_utf8_lossy(&out.stderr).contains("error: StringErrorForbidden"));

    // Error with unknown root kind rejected (Axiom A4)
    let out = run_dirt(
        &db,
        &["tee", "App.BadRoot", "--kind", "error"],
        Some("error BadRoot : MadeUpRoot { code: U64 }\n"),
    );
    assert!(!out.status.success());
    assert!(String::from_utf8_lossy(&out.stderr).contains("error: InvalidRootError"));

    let _ = std::fs::remove_file(&db);
}
