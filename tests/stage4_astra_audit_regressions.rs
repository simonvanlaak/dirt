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

/// Regression suite for GPT-6.3 Astra High's Stage 1–4 Audit findings.
#[test]
fn stage4_astra_stage1_4_audit_regressions() {
    let ts = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_nanos();
    let base = std::env::temp_dir().join(format!("dirt_s14_audit_{}", ts));
    std::fs::create_dir_all(&base).unwrap();
    let db = base.join("audit.db");

    assert!(run_dirt(&db, &["init"], None).status.success());
    assert!(run_dirt(&db, &["branch", "create", "dev"], None).status.success());
    assert!(run_dirt(&db, &["branch", "switch", "dev"], None).status.success());

    // 1. P0 #1: let-bound U8 preserves uint8_t width in C codegen!
    assert!(
        run_dirt(
            &db,
            &["tee", "A.u8_let", "--kind", "fn"],
            Some("fn u8_let(x: U8) -> Bool { let y = x; y.wrap_add(1) == 0 }\n"),
        )
        .status
        .success()
    );
    let c_out = String::from_utf8_lossy(&run_dirt(&db, &["dump", "--c"], None).stdout).to_string();
    assert!(
        c_out.contains("(uint8_t)((uint8_t)(y) + (uint8_t)(1ULL))"),
        "P0 #1: let-bound U8 must emit uint8_t arithmetic in C: {}",
        c_out
    );

    // 2. P0 #2: Transitive extern layer inside a pure fn called from a law MUST be rejected!
    let ext_batch = r#"
effect Clock { fn now() -> U64; }
extern layer RealClock : Clock { fn now() -> U64; }
fn hidden_extern() -> U64 { provide { RealClock } { Clock.now() } }
law sneaky_extern(x: U64) -> { hidden_extern() == x }
"#;
    assert!(run_dirt(&db, &["tee", "--ns", "A"], Some(ext_batch)).status.success());
    let chk = run_dirt(&db, &["check", "A.sneaky_extern"], None);
    assert!(!chk.status.success());
    assert!(
        String::from_utf8_lossy(&chk.stderr).contains("ExternLayerInPure"),
        "P0 #2: transitive extern layer in law must fail: {}",
        String::from_utf8_lossy(&chk.stderr)
    );
    assert!(run_dirt(&db, &["rm", "A.sneaky_extern"], None).status.success());

    // 3. P0 #3: Canonical hash includes @budget!
    assert!(
        run_dirt(&db, &["tee", "A.b1", "--kind", "fn"], Some("@budget(5)\nfn b1(x: U64) -> U64 { x }\n"))
            .status
            .success()
    );
    assert!(
        run_dirt(&db, &["tee", "A.b2", "--kind", "fn"], Some("@budget(10)\nfn b2(x: U64) -> U64 { x }\n"))
            .status
            .success()
    );
    let h1 = String::from_utf8_lossy(&run_dirt(&db, &["dump", "A.b1", "--norm"], None).stdout).to_string();
    let h2 = String::from_utf8_lossy(&run_dirt(&db, &["dump", "A.b2", "--norm"], None).stdout).to_string();
    assert_ne!(h1, h2, "P0 #3: different @budget must produce distinct canonical hashes!");

    // 4. P1 #8: Rewrite rejects non-Refl witness!
    assert!(
        run_dirt(&db, &["tee", "A.bad_rw", "--kind", "fn"], Some("fn bad_rw(x: U64) -> U64 { rewrite 123 in x }\n"))
            .status
            .success()
    );
    let rw_chk = run_dirt(&db, &["check", "A.bad_rw"], None);
    assert!(!rw_chk.status.success());
    assert!(String::from_utf8_lossy(&rw_chk.stderr).contains("InvalidRewrite"));
    assert!(run_dirt(&db, &["rm", "A.bad_rw"], None).status.success());

    // 5. P1 #12: Secret propagates through String.concat!
    assert!(
        run_dirt(&db, &["tee", "A.Tok", "--kind", "struct"], Some("@secret\nstruct Tok { v: String }\n"))
            .status
            .success()
    );
    let sec = run_dirt(&db, &["eval", "A.Tok { v: \"sec123\" }.v.concat(\"_x\")"], None);
    assert!(sec.status.success());
    let sec_out = String::from_utf8_lossy(&sec.stdout);
    assert!(sec_out.contains("<redacted>"), "P1 #12: secret concat must stay redacted: {}", sec_out);
    assert!(!sec_out.contains("sec123"));

    // 6. P1 #13: LSP & MCP preserve quoted string request ID "request_1"!
    let mcp_in = "{\"jsonrpc\":\"2.0\",\"id\":\"request_1\",\"method\":\"initialize\",\"params\":{}}\n";
    let mcp = run_dirt(&db, &["mcp"], Some(mcp_in));
    assert!(mcp.status.success());
    let mcp_out = String::from_utf8_lossy(&mcp.stdout);
    assert!(
        mcp_out.contains("\"id\":\"request_1\""),
        "P1 #13: MCP must preserve quoted string ID with underscore: {}",
        mcp_out
    );

    // 7. Self-Host Audit P0 #1: wrap_sub(2) MUST NOT satisfy termination!
    assert!(
        run_dirt(
            &db,
            &["tee", "A.bad_wrap_rec", "--kind", "fn"],
            Some("fn bad_wrap_rec(n: U64) -> U64 { if n == 0 { 0 } else { bad_wrap_rec(n.wrap_sub(2)) } }\n"),
        )
        .status
        .success()
    );
    let wr_chk = run_dirt(&db, &["check", "A.bad_wrap_rec"], None);
    assert!(!wr_chk.status.success());
    assert!(String::from_utf8_lossy(&wr_chk.stderr).contains("NonTerminatingRecursion"));
    assert!(run_dirt(&db, &["rm", "A.bad_wrap_rec"], None).status.success());

    // 8. Self-Host Audit P0 #2: Array<U64>.get_str(0) MUST fail with TypeMismatch!
    assert!(
        run_dirt(
            &db,
            &["tee", "A.bad_arr_ptr", "--kind", "fn"],
            Some("fn bad_arr_ptr() -> String { let a = Array::new().push(123); a.get_str(0) }\n"),
        )
        .status
        .success()
    );
    let arr_chk = run_dirt(&db, &["check", "A.bad_arr_ptr"], None);
    assert!(!arr_chk.status.success());
    assert!(String::from_utf8_lossy(&arr_chk.stderr).contains("TypeMismatch"));
    assert!(run_dirt(&db, &["rm", "A.bad_arr_ptr"], None).status.success());

    // 9. Self-Host Audit P0 #3: Z3 shadowing `let x = 255;` over `x: U8` MUST NOT prove `f(x) == 0`!
    let shad = "fn shadow_u8(x: U8) -> U64 { let x = 255; x.wrap_add(1) }\nlaw shadow_false(x: U8) -> { shadow_u8(x) == 0 }\n";
    assert!(run_dirt(&db, &["tee", "--ns", "A"], Some(shad)).status.success());
    let sh_chk = run_dirt(&db, &["check", "A.shadow_false"], None);
    assert!(!sh_chk.status.success(), "P0 #3: shadowed let x=255 must NOT prove == 0!");
    assert!(run_dirt(&db, &["rm", "A.shadow_false"], None).status.success());

    // 10. Self-Host Audit P0 #6: secret.byte_at(0) MUST stay <redacted>!
    let sec_b = run_dirt(&db, &["eval", "A.Tok { v: \"sec123\" }.v.byte_at(0)"], None);
    assert!(sec_b.status.success());
    assert!(String::from_utf8_lossy(&sec_b.stdout).contains("<redacted>"));

    let _ = std::fs::remove_dir_all(&base);
}
