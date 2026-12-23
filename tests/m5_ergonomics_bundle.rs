use std::io::Write;
use std::path::PathBuf;
use std::process::{Command, Output, Stdio};
use std::sync::atomic::{AtomicU64, Ordering};

static COUNTER: AtomicU64 = AtomicU64::new(0);

fn temp_path(label: &str) -> PathBuf {
    let n = COUNTER.fetch_add(1, Ordering::SeqCst);
    let mut p = std::env::temp_dir();
    p.push(format!("dirt_m5_{}_{}_{}", std::process::id(), label, n));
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
fn m5_batch_tee_wildcard_cat_bundle_pull_and_diff_run() {
    let db1 = temp_path("db1.dirt.db");
    let db2 = temp_path("db2.dirt.db");
    let bundle_path = temp_path("plow.dirt.bundle");

    assert!(run_dirt(&db1, &["init"], None).status.success());
    assert!(run_dirt(&db1, &["branch", "create", "v1"], None).status.success());
    assert!(run_dirt(&db1, &["branch", "switch", "v1"], None).status.success());

    // 1. Batch tee inserts 4 declarations in ONE command!
    let batch = r#"
enum State { Idle, Active }
error BadOp : Conflict { state: State }
fn step(s: State) -> Result<State, BadOp> {
    match s {
        State::Idle => Result::Ok(State::Active),
        State::Active => Result::Err(BadOp { state: State::Active }),
    }
}
law active_fails(_u: Unit) -> {
    match step(State::Active) {
        Result::Err(_) => true,
        Result::Ok(_) => false,
    } == true
}
"#;
    let out = run_dirt(&db1, &["tee", "--ns", "Demo"], Some(batch));
    assert!(out.status.success(), "{}", String::from_utf8_lossy(&out.stderr));
    assert!(String::from_utf8_lossy(&out.stdout).contains("batch_tee[4]{name,kind,status}:"));

    // 2. Wildcard cat reads entire namespace in ONE command!
    let cat_all = String::from_utf8_lossy(&run_dirt(&db1, &["cat", "Demo.*"], None).stdout).to_string();
    assert!(cat_all.contains("--- Demo.State (enum v1) ---"));
    assert!(cat_all.contains("--- Demo.step (fn v1) ---"));
    assert!(cat_all.contains("--- Demo.active_fails (law v1) ---"));

    // Merge to main and check with Z3
    assert!(run_dirt(&db1, &["propose", "--to", "main"], None).status.success());
    assert!(run_dirt(&db1, &["merge", "p1"], None).status.success());
    assert!(run_dirt(&db1, &["branch", "switch", "main"], None).status.success());
    assert!(run_dirt(&db1, &["check"], None).status.success());

    // 3. Bundle -> Pull into brand-new db2 (verifying BLAKE3 hashes on import!)
    let b_out = run_dirt(&db1, &["bundle", "main", "-o", bundle_path.to_str().unwrap()], None);
    assert!(b_out.status.success(), "{}", String::from_utf8_lossy(&b_out.stderr));
    assert!(bundle_path.exists());

    assert!(run_dirt(&db2, &["init"], None).status.success());
    let p_out = run_dirt(&db2, &["pull", bundle_path.to_str().unwrap(), "--branch", "imported"], None);
    assert!(p_out.status.success(), "{}", String::from_utf8_lossy(&p_out.stderr));
    assert!(run_dirt(&db2, &["branch", "switch", "imported"], None).status.success());
    assert!(run_dirt(&db2, &["check"], None).status.success());

    // 4. diff-run compares main vs v2 side-by-side!
    assert!(run_dirt(&db1, &["branch", "create", "v2"], None).status.success());
    assert!(run_dirt(&db1, &["branch", "switch", "v2"], None).status.success());
    assert!(
        run_dirt(
            &db1,
            &["tee", "Demo.step", "--kind", "fn"],
            Some("fn step(s: State) -> Result<State, BadOp> { Result::Ok(State::Idle) }\n"),
        )
        .status
        .success()
    );
    let dr = String::from_utf8_lossy(
        &run_dirt(&db1, &["diff-run", "main", "v2", "Demo.step(Demo.State::Idle)"], None).stdout,
    )
    .to_string();
    assert!(dr.contains("equivalent: false"), "got: {}", dr);
    assert!(dr.contains("main: Result::Ok(Demo.State::Active)"));
    assert!(dr.contains("v2: Result::Ok(Demo.State::Idle)"));

    let _ = std::fs::remove_file(&db1);
    let _ = std::fs::remove_file(&db2);
    let _ = std::fs::remove_file(&bundle_path);
}
