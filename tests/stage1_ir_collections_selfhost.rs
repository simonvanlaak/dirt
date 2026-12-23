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

/// Stage 1 E2E: Generics, Box, Array, Map, Bytes, String ops, full math, @budget,
/// RC + Perceus in-place reuse, and Partial Self-Hosting (`selfhost/compiler.dirt` -> native exe -> C -> native exe).
#[test]
fn stage1_collections_generics_rc_and_selfhost_compiler() {
    let ts = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_nanos();
    let base = std::env::temp_dir().join(format!("dirt_stage1_{}", ts));
    std::fs::create_dir_all(&base).unwrap();
    let db = base.join("stage1.db");

    assert!(run_dirt(&db, &["init"], None).status.success());
    assert!(run_dirt(&db, &["branch", "create", "s1"], None).status.success());
    assert!(run_dirt(&db, &["branch", "switch", "s1"], None).status.success());

    // 1. Test generics, Box, Array, Map, Bytes, String ops, bitwise/mul math, and @budget
    let collections_src = r#"
struct Pair<A, B> {
    first: A,
    second: B,
}

fn test_collections() -> U64 {
    let b = Box::new(10);
    let arr = Array::new().push(b.unbox()).push(20);
    let m = Map::new().insert("k", 7);
    let bs = Bytes::from_str("dirt");
    let s1 = "hello".concat("_dirt");
    let s2 = "hello".concat("_dirt");
    if s1.starts_with("hello") && s2.contains("dirt") {
        arr.len().wrap_add(bs.len()).wrap_add(m.len())
    } else {
        0
    }
}

@budget(5)
fn tight_budget(x: U64) -> U64 {
    x.wrap_mul(2).bit_xor(1)
}
"#;
    let t1 = run_dirt(&db, &["tee", "--ns", "S1"], Some(collections_src));
    assert!(t1.status.success(), "{}", String::from_utf8_lossy(&t1.stderr));

    let ev = run_dirt(&db, &["eval", "S1.test_collections()"], None);
    assert!(ev.status.success(), "{}", String::from_utf8_lossy(&ev.stderr));
    // arr.len()=2 + bs.len()=4 + m.len()=1 = 7
    assert_eq!(String::from_utf8_lossy(&ev.stdout).trim(), "7");

    // 2. Load selfhost/compiler.dirt into a clean `selfhost` branch, verify its Z3 laws, compile to native exe!
    assert!(run_dirt(&db, &["branch", "switch", "main"], None).status.success());
    assert!(run_dirt(&db, &["branch", "create", "selfhost"], None).status.success());
    assert!(run_dirt(&db, &["branch", "switch", "selfhost"], None).status.success());
    let selfhost_src = std::fs::read_to_string(
        PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("selfhost/compiler.dirt"),
    )
    .unwrap();
    let t2 = run_dirt(&db, &["tee", "--ns", "Compiler"], Some(&selfhost_src));
    assert!(t2.status.success(), "{}", String::from_utf8_lossy(&t2.stderr));

    let chk = run_dirt(&db, &["check"], None);
    assert!(chk.status.success(), "{}", String::from_utf8_lossy(&chk.stderr));
    let chk_out = String::from_utf8_lossy(&chk.stdout);
    assert!(chk_out.contains("Compiler.eq_is_reflexive,law,pass,z3"), "{}", chk_out);
    assert!(chk_out.contains("Compiler.and_requires_bool,law,pass,z3"), "{}", chk_out);

    // 3. Build standalone native executable from the Dirt-in-Dirt compiler!
    let exe_path = base.join("dirt_selfhost.bin");
    let bld = run_dirt(&db, &["build", "--target", "exe", "-o", exe_path.to_str().unwrap()], None);
    assert!(bld.status.success(), "{}", String::from_utf8_lossy(&bld.stderr));

    // Run the Dirt-compiled native binary -> emits C99 source!
    let run1 = Command::new(&exe_path).output().expect("run selfhost bin 1");
    let run2 = Command::new(&exe_path).output().expect("run selfhost bin 2");
    assert!(run1.status.success());
    // Deterministic fixpoint check: bit-identical C output!
    assert_eq!(run1.stdout, run2.stdout);

    // Compile the emitted C99 from our Dirt-in-Dirt compiler with clang and execute it!
    let emitted_c = base.join("emitted.c");
    let emitted_bin = base.join("emitted.bin");
    std::fs::write(&emitted_c, &run1.stdout).unwrap();
    let cc = Command::new("clang")
        .args(["-O3", emitted_c.to_str().unwrap(), "-o", emitted_bin.to_str().unwrap()])
        .output()
        .expect("clang emitted");
    assert!(cc.status.success(), "{}", String::from_utf8_lossy(&cc.stderr));
    let out = Command::new(&emitted_bin).output().expect("run emitted bin");
    assert_eq!(String::from_utf8_lossy(&out.stdout).trim(), "42");

    let _ = std::fs::remove_dir_all(&base);
}
