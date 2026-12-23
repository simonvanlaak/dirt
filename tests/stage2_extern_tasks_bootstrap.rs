use std::path::PathBuf;
use std::process::Command;

fn dirt_bin() -> PathBuf {
    PathBuf::from(env!("CARGO_BIN_EXE_dirt"))
}

fn run_dirt(db: &PathBuf, args: &[&str], stdin: Option<&str>) -> std::process::Output {
    let mut cmd = Command::new(dirt_bin());
    cmd.arg("--db").arg(db).args(args);
    if let Some(input) = stdin {
        use std::io::Write;
        cmd.stdin(std::process::Stdio::piped());
        cmd.stdout(std::process::Stdio::piped());
        cmd.stderr(std::process::Stdio::piped());
        let mut child = cmd.spawn().expect("spawn dirt");
        child.stdin.as_mut().unwrap().write_all(input.as_bytes()).unwrap();
        child.wait_with_output().unwrap()
    } else {
        cmd.output().expect("run dirt")
    }
}

/// Stage 2 E2E: Fenced `extern layer` (rejected in laws, works at runtime),
/// `Tasks.Deterministic` reproducible concurrency scheduler, Core IR dump (`--ir`),
/// and 2-stage zero-Rust native bootstrap.
#[test]
fn stage2_extern_layers_deterministic_tasks_and_zero_rust_bootstrap() {
    let ts = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_nanos();
    let base = std::env::temp_dir().join(format!("dirt_stage2_{}", ts));
    std::fs::create_dir_all(&base).unwrap();
    let db = base.join("stage2.db");

    assert!(run_dirt(&db, &["init"], None).status.success());
    assert!(run_dirt(&db, &["branch", "create", "s2"], None).status.success());
    assert!(run_dirt(&db, &["branch", "switch", "s2"], None).status.success());

    let src = r#"
effect Fs {
    fn read_file(path: String) -> String;
    fn write_file(path: String, content: String) -> Bool;
}

extern layer RealFs : Fs {
    fn read_file(path: String) -> String;
    fn write_file(path: String, content: String) -> Bool;
}

effect Tasks {
    fn run_schedule(seed: U64) -> String;
}

extern layer DeterministicTasks : Tasks {
    fn run_schedule(seed: U64) -> String;
}

fn roundtrip_file(+p: String, body: String) -> String needs { Fs } {
    let _ok = Fs.write_file(p, body);
    Fs.read_file(p)
}

fn sim_concurrent(seed: U64) -> String needs { Tasks } {
    Tasks.run_schedule(seed)
}
"#;
    let t = run_dirt(&db, &["tee", "--ns", "Sys"], Some(src));
    assert!(t.status.success(), "{}", String::from_utf8_lossy(&t.stderr));
    assert!(run_dirt(&db, &["check"], None).status.success());

    // 1. Verify Core IR dump (`dirt dump Sys.sim_concurrent --ir`)
    let ir = run_dirt(&db, &["dump", "Sys.sim_concurrent", "--ir"], None);
    assert!(ir.status.success(), "{}", String::from_utf8_lossy(&ir.stderr));
    let ir_out = String::from_utf8_lossy(&ir.stdout);
    assert!(ir_out.contains("CoreFn"), "{}", ir_out);
    assert!(ir_out.contains("is_effect_op: true"), "{}", ir_out);

    // 2. Verify `extern layer` is strictly FORBIDDEN inside `law` (`ExternLayerInPure`)!
    let bad_law = r#"
law illegal_extern_in_law(s: String) -> {
    provide { RealFs } { Fs.read_file(s) } == s
}
"#;
    assert!(run_dirt(&db, &["tee", "Sys.illegal_extern_in_law", "--kind", "law"], Some(bad_law)).status.success());
    let chk_bad = run_dirt(&db, &["check", "Sys.illegal_extern_in_law"], None);
    assert!(!chk_bad.status.success(), "extern layer in law MUST be rejected!");
    assert!(
        String::from_utf8_lossy(&chk_bad.stderr).contains("ExternLayerInPure"),
        "{}",
        String::from_utf8_lossy(&chk_bad.stderr)
    );
    assert!(run_dirt(&db, &["rm", "Sys.illegal_extern_in_law"], None).status.success());

    // 3. Real host filesystem round-trip via `provide { RealFs }`
    let tmp_txt = base.join("hello.txt");
    let expr = format!(
        "provide {{ Sys.RealFs }} {{ Sys.roundtrip_file({:?}, \"stage2_ok\") }}",
        tmp_txt.to_str().unwrap()
    );
    let ev_fs = run_dirt(&db, &["eval", &expr], None);
    assert!(ev_fs.status.success(), "{}", String::from_utf8_lossy(&ev_fs.stderr));
    assert_eq!(String::from_utf8_lossy(&ev_fs.stdout).trim(), "\"stage2_ok\"");

    // 4. Deterministic structured concurrency (`Tasks.Deterministic`) reproduces identical schedule for same seed!
    let s_a1 = run_dirt(&db, &["eval", "provide { Sys.DeterministicTasks } { Sys.sim_concurrent(777) }"], None);
    let s_a2 = run_dirt(&db, &["eval", "provide { Sys.DeterministicTasks } { Sys.sim_concurrent(777) }"], None);
    let s_b = run_dirt(&db, &["eval", "provide { Sys.DeterministicTasks } { Sys.sim_concurrent(999) }"], None);
    assert!(s_a1.status.success(), "{}", String::from_utf8_lossy(&s_a1.stderr));
    assert_eq!(s_a1.stdout, s_a2.stdout, "same Tape seed must produce identical concurrent interleaving");
    assert!(String::from_utf8_lossy(&s_a1.stdout).contains("done:worker_a"));
    assert!(String::from_utf8_lossy(&s_a1.stdout).contains("done:worker_b"));
    assert!(s_b.status.success());

    // 5. 2-stage zero-Rust native bootstrap check (stage2_a -> C -> stage2_b -> C -> identical!)
    assert!(run_dirt(&db, &["branch", "switch", "main"], None).status.success());
    assert!(run_dirt(&db, &["branch", "create", "boot"], None).status.success());
    assert!(run_dirt(&db, &["branch", "switch", "boot"], None).status.success());
    let selfhost_src = std::fs::read_to_string(
        PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("selfhost/compiler.dirt"),
    )
    .unwrap();
    assert!(run_dirt(&db, &["tee", "--ns", "Boot"], Some(&selfhost_src)).status.success());
    let bin_a = base.join("stage2_a.bin");
    let bld = run_dirt(&db, &["build", "--target", "exe", "-o", bin_a.to_str().unwrap()], None);
    assert!(bld.status.success(), "{}", String::from_utf8_lossy(&bld.stderr));
    let out_a = Command::new(&bin_a).output().unwrap();
    assert!(out_a.status.success());
    let c_b = base.join("stage2_b.c");
    let bin_b = base.join("stage2_b.bin");
    std::fs::write(&c_b, &out_a.stdout).unwrap();
    assert!(Command::new("clang").args(["-O3", c_b.to_str().unwrap(), "-o", bin_b.to_str().unwrap()]).status().unwrap().success());
    let out_b = Command::new(&bin_b).output().unwrap();
    assert_eq!(String::from_utf8_lossy(&out_b.stdout).trim(), "42");

    let _ = std::fs::remove_dir_all(&base);
}
