use std::io::Write;
use std::path::PathBuf;
use std::process::{Command, Stdio};

fn dirt_bin() -> PathBuf {
    PathBuf::from(env!("CARGO_BIN_EXE_dirt"))
}

fn run_dirt(db: &PathBuf, args: &[&str], stdin: Option<&str>) -> std::process::Output {
    let mut cmd = Command::new(dirt_bin());
    cmd.arg("--db").arg(db).args(args);
    if let Some(input) = stdin {
        cmd.stdin(Stdio::piped());
        cmd.stdout(Stdio::piped());
        cmd.stderr(Stdio::piped());
        let mut child = cmd.spawn().expect("spawn dirt");
        child.stdin.as_mut().unwrap().write_all(input.as_bytes()).unwrap();
        child.wait_with_output().unwrap()
    } else {
        cmd.output().expect("run dirt")
    }
}

/// Stage 5 Self-Hosted Parity E2E:
/// Runs ONLY the Dirt-compiled `stage2` binary (ZERO Rust!) through:
/// 1. Semantic/Type/Capability/Exhaustiveness/ClosedLaw rejections.
/// 2. Live Z3 SMT law verification (proves valid U8 law, falsifies invalid U8 wrap_add law).
/// 3. Full SQLite DB-native workflow (`init` -> protected `main` rejection -> `tee` -> `ls` -> `check` -> `merge` -> `build`)
///    dogfooding `selfhost/dirtc.dirt` itself inside `.dirt.db` and asserting bit-identical ELF output!
/// 4. GCC AddressSanitizer + LeakSanitizer + UndefinedBehaviorSanitizer on `stage2`'s emitted C99!
#[test]
fn stage5_selfhost_checker_z3_db_dogfood_and_asan() {
    let ts = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_nanos();
    let base = std::env::temp_dir().join(format!("dirt_s5_selfhost_{}", ts));
    let s1_dir = base.join("s1");
    let s2_dir = base.join("s2");
    let sdb_dir = base.join("sdb");
    std::fs::create_dir_all(&s1_dir).unwrap();
    std::fs::create_dir_all(&s2_dir).unwrap();
    std::fs::create_dir_all(&sdb_dir).unwrap();

    // Bootstrap Stage 1 (Rust -> dirtc) and Stage 2 (Stage 1 -> dirtc)
    let boot_db = base.join("boot.dirt.db");
    let dirtc_path = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("selfhost/dirtc.dirt");
    let dirtc_src = std::fs::read_to_string(&dirtc_path).unwrap();
    assert!(run_dirt(&boot_db, &["init"], None).status.success());
    assert!(run_dirt(&boot_db, &["branch", "create", "dev"], None).status.success());
    assert!(run_dirt(&boot_db, &["branch", "switch", "dev"], None).status.success());
    let t = run_dirt(&boot_db, &["tee", "--ns", "Dirtc"], Some(&dirtc_src));
    assert!(t.status.success(), "{}", String::from_utf8_lossy(&t.stderr));
    let stage1 = s1_dir.join("dirtc");
    let bld = run_dirt(&boot_db, &["build", "--target", "exe", "-o", stage1.to_str().unwrap()], None);
    assert!(bld.status.success(), "{}", String::from_utf8_lossy(&bld.stderr));

    let stage2 = s2_dir.join("dirtc");
    let r2 = Command::new(&stage1)
        .args([dirtc_path.to_str().unwrap(), stage2.to_str().unwrap()])
        .output()
        .expect("stage1 compile dirtc");
    assert!(r2.status.success(), "stage1 failed:\n{}\n{}", String::from_utf8_lossy(&r2.stdout), String::from_utf8_lossy(&r2.stderr));
    let s2_out = String::from_utf8_lossy(&r2.stdout);
    assert!(s2_out.contains("law_pass: dirtc_eq_reflexive,z3"), "{}", s2_out);
    assert!(s2_out.contains("law_pass: dirtc_and_rejects_u64,z3"), "{}", s2_out);
    assert!(s2_out.contains("law_pass: digit_not_ws,z3"), "{}", s2_out);

    // 1. Self-hosted semantic checker rejections (using ONLY `stage2`!)
    let bad_cases = [
        ("bad_ret.dirt", "fn main() -> U64 { true }\n", "TypeMismatch", 5),
        ("bad_if.dirt", "fn main() -> U64 { if 42 { 1 } else { 2 } }\n", "TypeMismatch", 5),
        (
            "bad_cap.dirt",
            "effect Io { fn println(msg: String) -> Bool; }\nfn main() -> U64 { let _x = Io.println(\"x\"); 0 }\n",
            "MissingCapability",
            5,
        ),
        (
            "bad_match.dirt",
            "fn f(x: U64) -> U64 { match x { 0 => 1 } }\nfn main() -> U64 { f(0) }\n",
            "NonExhaustiveMatch",
            5,
        ),
        (
            "bad_closed.dirt",
            "law unit_test() -> { 1 == 1 }\nfn main() -> U64 { 0 }\n",
            "ClosedLaw",
            5,
        ),
        (
            "bad_law.dirt",
            "law u8_false(x: U8) -> { x.wrap_add(1) > x }\nfn main() -> U64 { 0 }\n",
            "LawFalsified",
            6,
        ),
    ];
    for (fname, code, expected_err, expected_code) in bad_cases {
        let fpath = base.join(fname);
        let opath = base.join(format!("{}.bin", fname));
        std::fs::write(&fpath, code).unwrap();
        let res = Command::new(&stage2)
            .args([fpath.to_str().unwrap(), opath.to_str().unwrap()])
            .output()
            .unwrap();
        assert_eq!(
            res.status.code(),
            Some(expected_code),
            "case {} unexpected exit: stdout={}",
            fname,
            String::from_utf8_lossy(&res.stdout)
        );
        assert!(
            String::from_utf8_lossy(&res.stdout).contains(expected_err),
            "case {} missing {}: stdout={}",
            fname,
            expected_err,
            String::from_utf8_lossy(&res.stdout)
        );
    }

    // 2. Valid U8 law proved by self-hosted `stage2` + Z3
    let ok_law_path = base.join("ok_law.dirt");
    let ok_law_bin = base.join("ok_law.bin");
    std::fs::write(
        &ok_law_path,
        "law u8_id(x: U8) -> { x.wrap_add(0) == x }\nfn main() -> U64 { 0 }\n",
    )
    .unwrap();
    let ok_res = Command::new(&stage2)
        .args([ok_law_path.to_str().unwrap(), ok_law_bin.to_str().unwrap()])
        .output()
        .unwrap();
    assert!(ok_res.status.success(), "{}", String::from_utf8_lossy(&ok_res.stdout));
    assert!(String::from_utf8_lossy(&ok_res.stdout).contains("law_pass: u8_id,z3"));

    // 3. Full ZERO-RUST SQLite DB-Native Dogfooding Workflow using ONLY `stage2`!
    let self_db = base.join("dogfood.dirt.db");
    let init_r = Command::new(&stage2).args(["init", self_db.to_str().unwrap()]).output().unwrap();
    assert!(init_r.status.success(), "{}", String::from_utf8_lossy(&init_r.stdout));

    // Direct write to protected `main` MUST be rejected!
    let prot_r = Command::new(&stage2)
        .args(["tee", self_db.to_str().unwrap(), "main", "compiler", dirtc_path.to_str().unwrap()])
        .output()
        .unwrap();
    assert_eq!(prot_r.status.code(), Some(7));
    assert!(String::from_utf8_lossy(&prot_r.stdout).contains("ProtectedBranch"));

    // Store `selfhost/dirtc.dirt` itself into SQLite branch `dev`!
    let tee_r = Command::new(&stage2)
        .args(["tee", self_db.to_str().unwrap(), "dev", "compiler", dirtc_path.to_str().unwrap()])
        .output()
        .unwrap();
    assert!(tee_r.status.success(), "{}", String::from_utf8_lossy(&tee_r.stdout));

    let ls_r = Command::new(&stage2).args(["ls", self_db.to_str().unwrap(), "dev"]).output().unwrap();
    assert!(ls_r.status.success());
    assert_eq!(String::from_utf8_lossy(&ls_r.stdout).trim(), "compiler");

    // Verify all types, capabilities, and Z3 laws directly from SQLite!
    let chk_r = Command::new(&stage2).args(["check", self_db.to_str().unwrap(), "dev"]).output().unwrap();
    assert!(chk_r.status.success(), "{}", String::from_utf8_lossy(&chk_r.stdout));
    assert!(String::from_utf8_lossy(&chk_r.stdout).contains("check: ok"));

    // Proof-gated merge `dev` -> `main` in SQLite!
    let mrg_r = Command::new(&stage2).args(["merge", self_db.to_str().unwrap(), "dev"]).output().unwrap();
    assert!(mrg_r.status.success(), "{}", String::from_utf8_lossy(&mrg_r.stdout));
    assert!(String::from_utf8_lossy(&mrg_r.stdout).contains("merged: dev -> main"));

    // Build native `dirtc` directly from SQLite `main` with ZERO Rust — and verify bit-identical ELF!
    let stage_db_bin = sdb_dir.join("dirtc");
    let db_bld = Command::new(&stage2)
        .args(["build", self_db.to_str().unwrap(), "main", stage_db_bin.to_str().unwrap()])
        .output()
        .unwrap();
    assert!(db_bld.status.success(), "{}", String::from_utf8_lossy(&db_bld.stdout));

    let h_stage2 = blake3::hash(&std::fs::read(&stage2).unwrap());
    let h_db_bin = blake3::hash(&std::fs::read(&stage_db_bin).unwrap());
    assert_eq!(
        h_stage2, h_db_bin,
        "ELF compiled directly from SQLite DB must be bit-for-bit identical to stage2!"
    );

    // 4. Compile `stage2`'s emitted C99 (`s2/dirtc.c`) under GCC ASan + LSan + UBSan and run it!
    let s2_c = s2_dir.join("dirtc.c");
    let asan_bin = base.join("dirtc_asan");
    let gcc_r = Command::new("gcc")
        .args([
            "-std=gnu11",
            "-O1",
            "-g",
            "-fsanitize=address,undefined",
            "-fno-omit-frame-pointer",
            s2_c.to_str().unwrap(),
            "-o",
            asan_bin.to_str().unwrap(),
        ])
        .output()
        .expect("gcc asan on dirtc.c");
    assert!(gcc_r.status.success(), "GCC ASan failed:\n{}", String::from_utf8_lossy(&gcc_r.stderr));

    let asan_out_bin = base.join("ok_law_asan.bin");
    let asan_run = Command::new(&asan_bin)
        .args([ok_law_path.to_str().unwrap(), asan_out_bin.to_str().unwrap()])
        .env("ASAN_OPTIONS", "detect_leaks=1:halt_on_error=1")
        .env("UBSAN_OPTIONS", "print_stacktrace=1:halt_on_error=1")
        .output()
        .expect("run dirtc_asan");
    assert!(
        asan_run.status.success(),
        "self-hosted dirtc failed ASan/LSan/UBSan!\nstdout: {}\nstderr: {}",
        String::from_utf8_lossy(&asan_run.stdout),
        String::from_utf8_lossy(&asan_run.stderr)
    );
}
