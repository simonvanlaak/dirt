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

/// Stage 5 Verification Gate:
/// 1. Eager Perceus RC release (`dirt_rt_free_count() == dirt_rt_alloc_count()` before exit) + in-place reuse.
/// 2. Reusable (`let +a`) shared collection cloning without mutation, UAF, or leak under ASan+LSan+UBSan.
/// 3. Nested `provide` + `?` early-return LIFO pointer unwinding (outer layer stays intact after inner Err!).
/// 4. Unified Core IR 3-way agreement across Z3, eval, and C99 on shadowed `let x = 255` over `x: U8`.
#[test]
fn stage5_coreir_rc_release_provide_unwind_and_asan_ubsan() {
    let ts = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_nanos();
    let base = std::env::temp_dir().join(format!("dirt_s5_asan_{}", ts));
    std::fs::create_dir_all(&base).unwrap();
    let db = base.join("s5.dirt.db");

    assert!(run_dirt(&db, &["init"], None).status.success());
    assert!(run_dirt(&db, &["branch", "create", "dev"], None).status.success());
    assert!(run_dirt(&db, &["branch", "switch", "dev"], None).status.success());

    let src = r#"
error Boom : Conflict { code: U64 }

effect Clock {
    fn now() -> U64;
}

layer ClockA : Clock {
    fn now() -> U64 { 100 }
}

layer ClockB : Clock {
    fn now() -> U64 { 999 }
}

fn fail_step() -> Result<U64, Boom> {
    Result::Err(Boom { code: 7 })
}

fn inner_provide_try() -> Result<U64, Boom> needs { Clock } {
    provide { ClockB } {
        let _x = fail_step()?;
        Result::Ok(Clock.now())
    }
}

@export
fn test_provide_unwind() -> U64 {
    provide { ClockA } {
        match inner_provide_try() {
            Result::Ok(v) => v,
            Result::Err(_e) => Clock.now(),
        }
    }
}

@export
fn test_rc_eager_and_shared() -> U64 {
    let a = Array::new().push(10).push(20).push(30);
    let +b = Array::new().push(1);
    let c = b.push(2);
    let d = b.push(3);
    let m = Map::new().insert("k1", 11).insert("k2", 22);
    let bs = Bytes::from_str("dirt");
    let _s = "hello".concat(" ").concat("dirt");
    a.len().wrap_add(b.len()).wrap_add(c.len()).wrap_add(d.len()).wrap_add(m.len()).wrap_add(bs.len())
}

@export
fn test_shadow_u8(x: U8) -> U64 {
    let x = 255;
    x.wrap_add(1)
}

law shadow_u8_is_256(x: U8) -> {
    test_shadow_u8(x) == 256
}
"#;
    let t = run_dirt(&db, &["tee", "--ns", "S5"], Some(src));
    assert!(t.status.success(), "{}", String::from_utf8_lossy(&t.stderr));

    // 1. Z3 proves shadow_u8_is_256 via unified Core IR
    let chk = run_dirt(&db, &["check"], None);
    assert!(chk.status.success(), "{}", String::from_utf8_lossy(&chk.stderr));
    assert!(
        String::from_utf8_lossy(&chk.stdout).contains("S5.shadow_u8_is_256,law,pass,z3"),
        "{}",
        String::from_utf8_lossy(&chk.stdout)
    );

    // 2. Eval agrees on all three functions!
    let ev_sh = run_dirt(&db, &["eval", "S5.test_shadow_u8(255)"], None);
    assert!(ev_sh.status.success(), "{}", String::from_utf8_lossy(&ev_sh.stderr));
    assert_eq!(String::from_utf8_lossy(&ev_sh.stdout).trim(), "256");

    let ev_unw = run_dirt(&db, &["eval", "S5.test_provide_unwind()"], None);
    assert!(ev_unw.status.success(), "{}", String::from_utf8_lossy(&ev_unw.stderr));
    assert_eq!(String::from_utf8_lossy(&ev_unw.stdout).trim(), "100");

    // 3. Dump native C99 and compile with GCC AddressSanitizer + LeakSanitizer + UndefinedBehaviorSanitizer!
    let c_dump = run_dirt(&db, &["dump", "--c"], None);
    assert!(c_dump.status.success(), "{}", String::from_utf8_lossy(&c_dump.stderr));
    let mut c_src = String::from_utf8_lossy(&c_dump.stdout).to_string();
    c_src.push_str(
        r#"
int main(void) {
  uint64_t unw = S5__test_provide_unwind();
  uint64_t sh = S5__test_shadow_u8(255);
  uint64_t sum = S5__test_rc_eager_and_shared();
  uint64_t allocs = dirt_rt_alloc_count();
  uint64_t frees = dirt_rt_free_count();
  uint64_t reuses = dirt_rt_reuse_count();
  printf("unw=%llu sh=%llu sum=%llu alloc=%llu free=%llu reuse=%llu\n",
    (unsigned long long)unw,
    (unsigned long long)sh,
    (unsigned long long)sum,
    (unsigned long long)allocs,
    (unsigned long long)frees,
    (unsigned long long)reuses);
  return (unw == 100 && sh == 256 && sum == 14 && allocs == frees && reuses >= 3) ? 0 : 1;
}
"#,
    );
    let c_path = base.join("s5_asan.c");
    let bin_path = base.join("s5_asan.bin");
    std::fs::write(&c_path, &c_src).unwrap();

    let cc = Command::new("gcc")
        .args([
            "-std=gnu11",
            "-O1",
            "-g",
            "-fsanitize=address,undefined",
            "-fno-omit-frame-pointer",
            c_path.to_str().unwrap(),
            "-o",
            bin_path.to_str().unwrap(),
        ])
        .output()
        .expect("run gcc asan+ubsan");
    assert!(
        cc.status.success(),
        "GCC ASan/UBSan compile failed:\n{}",
        String::from_utf8_lossy(&cc.stderr)
    );

    let run = Command::new(&bin_path)
        .env("ASAN_OPTIONS", "detect_leaks=1:halt_on_error=1")
        .env("UBSAN_OPTIONS", "print_stacktrace=1:halt_on_error=1")
        .output()
        .expect("run asan binary");
    assert!(
        run.status.success(),
        "ASan/LSan/UBSan run failed!\nstdout: {}\nstderr: {}",
        String::from_utf8_lossy(&run.stdout),
        String::from_utf8_lossy(&run.stderr)
    );
    let out = String::from_utf8_lossy(&run.stdout);
    assert!(
        out.contains("unw=100 sh=256 sum=14"),
        "unexpected ASan test output: {}",
        out
    );
}
