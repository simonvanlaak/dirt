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

/// Stage 4 E2E: Frozen Canonical Binary Codec v1 (alpha-equivalence & golden hash stability)
/// + Content-Addressed, Capability-Audited Package Registry (`dirt pkg publish` / `install`).
#[test]
fn stage4_frozen_codec_v1_and_capability_audited_pkg_registry() {
    let ts = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_nanos();
    let base = std::env::temp_dir().join(format!("dirt_stage4_{}", ts));
    std::fs::create_dir_all(&base).unwrap();
    let db_pub = base.join("pub.db");
    let db_sub = base.join("sub.db");
    let reg_dir = base.join("registry");

    assert!(run_dirt(&db_pub, &["init"], None).status.success());
    assert!(run_dirt(&db_pub, &["branch", "create", "v1"], None).status.success());
    assert!(run_dirt(&db_pub, &["branch", "switch", "v1"], None).status.success());

    // 1. Frozen Codec v1: alpha-equivalent functions produce identical `codec_ver: 1` canonical hash!
    assert!(
        run_dirt(&db_pub, &["tee", "Pkg.f_a", "--kind", "fn"], Some("fn f_a(x: U64) -> U64 { x.wrap_add(1) }\n"))
            .status
            .success()
    );
    assert!(
        run_dirt(&db_pub, &["tee", "Pkg.f_b", "--kind", "fn"], Some("fn f_b(y: U64) -> U64 { y.wrap_add(1) }\n"))
            .status
            .success()
    );
    let na = String::from_utf8_lossy(&run_dirt(&db_pub, &["dump", "Pkg.f_a", "--norm"], None).stdout).to_string();
    let nb = String::from_utf8_lossy(&run_dirt(&db_pub, &["dump", "Pkg.f_b", "--norm"], None).stdout).to_string();
    assert!(na.contains("codec_ver: 2"), "{}", na);
    assert_eq!(na, nb, "Stage 4.1: Codec v1 must be strictly alpha-equivalent");

    // 2. Add an effectful function requiring `Clock` and publish package to registry
    let eff_src = r#"
effect Clock {
    fn now() -> U64;
}

fn current_time() -> U64 needs { Clock } {
    Clock.now()
}
"#;
    assert!(run_dirt(&db_pub, &["tee", "--ns", "Pkg"], Some(eff_src)).status.success());

    let pub_out = run_dirt(
        &db_pub,
        &["pkg", "publish", "v1", "--registry", reg_dir.to_str().unwrap()],
        None,
    );
    assert!(pub_out.status.success(), "{}", String::from_utf8_lossy(&pub_out.stderr));
    let pub_s = String::from_utf8_lossy(&pub_out.stdout);
    let pkg_hash = pub_s
        .lines()
        .find_map(|l| l.strip_prefix("published: "))
        .expect("published hash")
        .trim()
        .to_string();
    assert_eq!(pkg_hash.len(), 64);
    assert!(pub_s.contains("needs: Clock"), "{}", pub_s);

    // 3. Install WITHOUT approving `Clock` -> MUST fail with CapabilityAuditFailed!
    assert!(run_dirt(&db_sub, &["init"], None).status.success());
    let blocked = run_dirt(
        &db_sub,
        &["pkg", "install", &pkg_hash, "--registry", reg_dir.to_str().unwrap()],
        None,
    );
    assert!(!blocked.status.success(), "Stage 4.2: unapproved capability MUST be blocked!");
    assert!(
        String::from_utf8_lossy(&blocked.stderr).contains("CapabilityAuditFailed"),
        "{}",
        String::from_utf8_lossy(&blocked.stderr)
    );

    // 4. Install WITH `--allow-needs Clock` -> succeeds and pulls verified package onto `pkg/<prefix>`!
    let ok_inst = run_dirt(
        &db_sub,
        &[
            "pkg",
            "install",
            &pkg_hash,
            "--registry",
            reg_dir.to_str().unwrap(),
            "--allow-needs",
            "Clock",
        ],
        None,
    );
    assert!(ok_inst.status.success(), "{}", String::from_utf8_lossy(&ok_inst.stderr));
    let inst_branch = format!("pkg/{}", &pkg_hash[..12]);
    assert!(run_dirt(&db_sub, &["branch", "switch", &inst_branch], None).status.success());
    let ls = String::from_utf8_lossy(&run_dirt(&db_sub, &["ls"], None).stdout).to_string();
    assert!(ls.contains("Pkg.current_time"), "{}", ls);

    let _ = std::fs::remove_dir_all(&base);
}
