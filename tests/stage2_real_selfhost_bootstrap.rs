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

/// TRUE 3-STAGE SELF-HOSTING BOOTSTRAP TEST:
/// 1. Stage 1: Rust `dirt` verifies Z3 laws on `selfhost/dirtc.dirt` and builds `dirtc_stage1` (ZERO Rust!).
/// 2. Stage 2: `dirtc_stage1` compiles `selfhost/dirtc.dirt` ITSELF -> `dirtc_stage2.c` + `dirtc_stage2`!
/// 3. Stage 3: `dirtc_stage2` compiles `selfhost/dirtc.dirt` ITSELF -> `dirtc_stage3.c` + `dirtc_stage3`!
/// 4. Proves FIXPOINT: `dirtc_stage2.c == dirtc_stage3.c` AND `blake3(dirtc_stage2) == blake3(dirtc_stage3)`!
/// 5. Exercises `dirtc_stage3` on multi-function user programs (enums, structs, recursion, URLs, comments, shell-metachar paths).
#[test]
fn real_selfhost_dirtc_cli_compiles_programs_and_enforces_axioms() {
    let ts = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_nanos();
    let base = std::env::temp_dir().join(format!("dirt_full_selfhost_{}", ts));
    std::fs::create_dir_all(&base).unwrap();
    let db = base.join("dirtc.db");

    assert!(run_dirt(&db, &["init"], None).status.success());
    assert!(run_dirt(&db, &["branch", "create", "selfhost"], None).status.success());
    assert!(run_dirt(&db, &["branch", "switch", "selfhost"], None).status.success());

    let dirtc_path = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("selfhost/dirtc.dirt");
    let dirtc_src = std::fs::read_to_string(&dirtc_path).unwrap();
    let t = run_dirt(&db, &["tee", "--ns", "Dirtc"], Some(&dirtc_src));
    assert!(t.status.success(), "tee failed: {}", String::from_utf8_lossy(&t.stderr));

    // Verify all Z3 laws on the self-hosting compiler itself!
    let chk = run_dirt(&db, &["check"], None);
    assert!(chk.status.success(), "check failed: {}", String::from_utf8_lossy(&chk.stderr));
    let chk_out = String::from_utf8_lossy(&chk.stdout);
    assert!(chk_out.contains("Dirtc.dirtc_eq_reflexive,law,pass,z3"), "{}", chk_out);
    assert!(chk_out.contains("Dirtc.dirtc_and_rejects_u64,law,pass,z3"), "{}", chk_out);
    assert!(chk_out.contains("Dirtc.digit_not_ws,law,pass,z3"), "{}", chk_out);

    // STAGE 1: Rust builds `dirtc_stage1` (standalone native ELF, zero Rust)
    let stage1 = base.join("dirtc_stage1");
    let bld = run_dirt(&db, &["build", "--target", "exe", "-o", stage1.to_str().unwrap()], None);
    assert!(bld.status.success(), "stage1 build failed: {}", String::from_utf8_lossy(&bld.stderr));

    // STAGE 2: `dirtc_stage1` compiles `selfhost/dirtc.dirt` ITSELF!
    let dir2 = base.join("s2");
    let dir3 = base.join("s3");
    std::fs::create_dir_all(&dir2).unwrap();
    std::fs::create_dir_all(&dir3).unwrap();
    let stage2 = dir2.join("dirtc");
    let r_s2 = Command::new(&stage1)
        .current_dir(&dir2)
        .args([dirtc_path.to_str().unwrap(), "dirtc"])
        .output()
        .unwrap();
    assert_eq!(
        r_s2.status.code(),
        Some(0),
        "STAGE 2 self-compilation failed!\nstdout: {}\nstderr: {}",
        String::from_utf8_lossy(&r_s2.stdout),
        String::from_utf8_lossy(&r_s2.stderr)
    );

    // STAGE 3: `dirtc_stage2` compiles `selfhost/dirtc.dirt` ITSELF!
    let stage3 = dir3.join("dirtc");
    let r_s3 = Command::new(&stage2)
        .current_dir(&dir3)
        .args([dirtc_path.to_str().unwrap(), "dirtc"])
        .output()
        .unwrap();
    assert_eq!(
        r_s3.status.code(),
        Some(0),
        "STAGE 3 self-compilation failed!\nstdout: {}\nstderr: {}",
        String::from_utf8_lossy(&r_s3.stdout),
        String::from_utf8_lossy(&r_s3.stderr)
    );

    // FIXPOINT PROOF: Stage 2 and Stage 3 emit BIT-FOR-BIT IDENTICAL C99 and IDENTICAL ELF BINARIES!
    let c2 = std::fs::read(dir2.join("dirtc.c")).unwrap();
    let c3 = std::fs::read(dir3.join("dirtc.c")).unwrap();
    assert_eq!(c2, c3, "Stage 2 and Stage 3 emitted C99 MUST be bit-for-bit identical!");

    let bin2 = std::fs::read(&stage2).unwrap();
    let bin3 = std::fs::read(&stage3).unwrap();
    assert_eq!(
        blake3::hash(&bin2),
        blake3::hash(&bin3),
        "Stage 2 and Stage 3 native binaries MUST have identical BLAKE3 hashes!"
    );

    // Now test `dirtc_stage3` (100% Dirt-compiled-by-Dirt!) on real user programs & edge cases:
    // 1. Missing args -> exit 1
    let r_usage = Command::new(&stage3).output().unwrap();
    assert_eq!(r_usage.status.code(), Some(1));

    // 2. Real // comment rejected with exit 2
    let bad_src = base.join("bad.dirt");
    let bad_out = base.join("bad.out");
    std::fs::write(&bad_src, "// forbidden comment\nfn main() -> U64 { 0 }\n").unwrap();
    let r_bad = Command::new(&stage3)
        .args([bad_src.to_str().unwrap(), bad_out.to_str().unwrap()])
        .output()
        .unwrap();
    assert_eq!(r_bad.status.code(), Some(2));
    assert!(String::from_utf8_lossy(&r_bad.stdout).contains("CommentsForbidden"));

    // 3. Multi-function recursive + enum + struct + URL string literal program compiled by `dirtc_stage3`!
    let app_src = base.join("app.dirt");
    let app_out = base.join("app.bin");
    std::fs::write(
        &app_src,
        r#"
enum Mode {
    Fast,
    Safe,
}

struct Pair {
    a: U64,
    b: U64,
}

fn sum_down(rem: U64, acc: U64) -> U64 {
    if rem == 0 {
        acc
    } else {
        sum_down(rem.sat_sub(1), acc.wrap_add(rem))
    }
}

fn pick_mode(m: Mode) -> U64 {
    match m {
        Mode::Fast => 10,
        Mode::Safe => 20,
    }
}

fn main() -> String {
    let p = Pair { a: sum_down(5, 0), b: pick_mode(Mode::Safe) };
    let eq_ok = Mode::Fast == Mode::Fast && Mode::Fast != Mode::Safe;
    let dec = if eq_ok { 010 } else { 0 };
    let url = "https://dirt.dev/";
    url.concat(p.a.wrap_add(p.b).wrap_add(dec).to_str())
}
"#,
    )
    .unwrap();
    let r_app = Command::new(&stage3)
        .args([app_src.to_str().unwrap(), app_out.to_str().unwrap()])
        .output()
        .unwrap();
    assert_eq!(
        r_app.status.code(),
        Some(0),
        "stage3 failed to compile multi-fn app: {}",
        String::from_utf8_lossy(&r_app.stdout)
    );
    let app_run = Command::new(&app_out).output().unwrap();
    assert!(app_run.status.success());
    // sum_down(5, 0) = 15; pick_mode(Safe) = 20; 010 (decimal 10, NOT octal 8!) => 45
    assert_eq!(String::from_utf8_lossy(&app_run.stdout).trim(), "https://dirt.dev/45");

    // 3b (P1 #8): Unclosed brace `fn main() -> U64 { 0` MUST be rejected by `stage3` (exit 5)!
    let unclosed = base.join("unclosed.dirt");
    let unclosed_out = base.join("unclosed.bin");
    std::fs::write(&unclosed, "fn main() -> U64 { 0\n").unwrap();
    let r_unc = Command::new(&stage3)
        .args([unclosed.to_str().unwrap(), unclosed_out.to_str().unwrap()])
        .output()
        .unwrap();
    assert_eq!(r_unc.status.code(), Some(5), "unclosed brace must fail with exit 5");

    // 3c (P0 #5): Pure layer named `RealFs` MUST NOT bind to real host operations!
    let fake_ext = base.join("fake_ext.dirt");
    let fake_ext_out = base.join("fake_ext.bin");
    std::fs::write(
        &fake_ext,
        "effect Fs { fn read_file(path: String) -> String; }\nlayer RealFs : Fs { fn read_file(path: String) -> String { \"\" } }\nfn main() -> String { provide { RealFs } { Fs.read_file(\"/etc/hostname\") } }\n",
    )
    .unwrap();
    let r_fake = Command::new(&stage3)
        .args([fake_ext.to_str().unwrap(), fake_ext_out.to_str().unwrap()])
        .output()
        .unwrap();
    assert_eq!(r_fake.status.code(), Some(5), "pure layer named RealFs must not hijack host ops");

    // 4. Shell metacharacters in output path -> zero shell injection!
    let marker = base.join("pwned_marker");
    let tricky_out = base.join("ans;touch pwned_marker;.bin");
    let r_tricky = Command::new(&stage3)
        .current_dir(&base)
        .args([app_src.to_str().unwrap(), tricky_out.to_str().unwrap()])
        .output()
        .unwrap();
    assert_eq!(r_tricky.status.code(), Some(0));
    assert!(!marker.exists(), "shell metacharacters in path MUST NOT execute!");

    // 5. Non-existent directory -> IoFailed exit 3
    let r_io = Command::new(&stage3)
        .args([app_src.to_str().unwrap(), "/no/such/dirt/dir/out.bin"])
        .output()
        .unwrap();
    assert_eq!(r_io.status.code(), Some(3));

    let _ = std::fs::remove_dir_all(&base);
}
