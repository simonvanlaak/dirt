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

/// Regression tests for ALL 11 findings (5 P0 + 6 P1) from GPT-6.3 Astra High's Final Audit.
#[test]
fn m5_astra_final_audit_all_11_regressions() {
    let ts = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_nanos();
    let base = std::env::temp_dir().join(format!("dirt_astra_final_{}", ts));
    std::fs::create_dir_all(&base).unwrap();

    // --- P0 #1: SMT variable capture via match binder named `layer__App__Fixed__now` ---
    {
        let db = base.join("p0_1_smt_capture.db");
        assert!(run_dirt(&db, &["init"], None).status.success());
        assert!(run_dirt(&db, &["branch", "create", "dev"], None).status.success());
        assert!(run_dirt(&db, &["branch", "switch", "dev"], None).status.success());
        let batch = r#"
effect Clock {
    fn now() -> U64;
}

layer Fixed : Clock {
    fn now() -> U64 { 1 }
}

law bad_capture(x: U64) -> {
    provide { Fixed } {
        match x {
            lm__app__fixed__now => Clock.now(),
        }
    } == x
}
"#;
        let t = run_dirt(&db, &["tee", "--ns", "App"], Some(batch));
        assert!(t.status.success(), "{}", String::from_utf8_lossy(&t.stderr));
        let chk = run_dirt(&db, &["check"], None);
        assert!(!chk.status.success(), "P0 #1: false law via SMT variable capture MUST be falsified!");
    }

    // --- P0 #2: Effect capability gates & layer method signature exactness ---
    {
        let db = base.join("p0_2_effects.db");
        assert!(run_dirt(&db, &["init"], None).status.success());
        assert!(run_dirt(&db, &["branch", "create", "dev"], None).status.success());
        assert!(run_dirt(&db, &["branch", "switch", "dev"], None).status.success());
        let batch = r#"
effect Clock {
    fn now() -> U64;
}

fn sneaky_pure() -> U64 {
    Clock.now()
}
"#;
        assert!(run_dirt(&db, &["tee", "--ns", "App"], Some(batch)).status.success());
        let chk = run_dirt(&db, &["check"], None);
        assert!(!chk.status.success());
        assert!(
            String::from_utf8_lossy(&chk.stderr).contains("MissingCapability"),
            "P0 #2: pure fn calling Clock.now() without needs must fail: {}",
            String::from_utf8_lossy(&chk.stderr)
        );

        // Layer with mismatched return type must also fail
        let bad_layer = r#"
layer BadClock : Clock {
    fn now() -> Bool { true }
}
"#;
        assert!(run_dirt(&db, &["tee", "App.BadClock", "--kind", "layer"], Some(bad_layer)).status.success());
        let chk2 = run_dirt(&db, &["check", "App.BadClock"], None);
        assert!(!chk2.status.success());
        assert!(
            String::from_utf8_lossy(&chk2.stderr).contains("SignatureMismatch"),
            "P0 #2: layer method signature mismatch must fail: {}",
            String::from_utf8_lossy(&chk2.stderr)
        );
    }

    // --- P0 #3 & P0 #4: Protected `main` on `pull` + tampered bundle rejection ---
    {
        let db1 = base.join("p0_3_src.db");
        let db2 = base.join("p0_3_dst.db");
        let bundle = base.join("out.dirt.bundle");
        assert!(run_dirt(&db1, &["init"], None).status.success());
        assert!(run_dirt(&db1, &["branch", "create", "dev"], None).status.success());
        assert!(run_dirt(&db1, &["branch", "switch", "dev"], None).status.success());
        assert!(
            run_dirt(&db1, &["tee", "App.id", "--kind", "fn"], Some("fn id(x: U64) -> U64 { x }\n"))
                .status
                .success()
        );
        assert!(run_dirt(&db1, &["bundle", "dev", "-o", bundle.to_str().unwrap()], None).status.success());

        assert!(run_dirt(&db2, &["init"], None).status.success());
        let pull_main = run_dirt(&db2, &["pull", bundle.to_str().unwrap(), "--branch", "main"], None);
        assert!(!pull_main.status.success(), "P0 #3: pull --branch main MUST be rejected!");
        assert!(
            String::from_utf8_lossy(&pull_main.stderr).contains("BranchProtected"),
            "{}",
            String::from_utf8_lossy(&pull_main.stderr)
        );

        // P0 #4: Tamper source bytes inside the bundle file -> must fail integrity check!
        let mut raw = std::fs::read(&bundle).unwrap();
        let needle = b"fn id(x: U64) -> U64 { x }";
        if let Some(pos) = raw.windows(needle.len()).position(|w| w == needle) {
            raw[pos + needle.len() - 3] = b'0';
        }
        let tampered = base.join("tampered.dirt.bundle");
        std::fs::write(&tampered, &raw).unwrap();
        let pull_bad = run_dirt(&db2, &["pull", tampered.to_str().unwrap(), "--branch", "feat"], None);
        assert!(!pull_bad.status.success(), "P0 #4: tampered bundle source MUST be rejected!");
    }

    // --- P0 #5: Cross-namespace short name hashing invalidates cached pass ---
    {
        let db = base.join("p0_5_cross_ns.db");
        assert!(run_dirt(&db, &["init"], None).status.success());
        assert!(run_dirt(&db, &["branch", "create", "dev"], None).status.success());
        assert!(run_dirt(&db, &["branch", "switch", "dev"], None).status.success());
        assert!(
            run_dirt(&db, &["tee", "Lib.magic", "--kind", "fn"], Some("fn magic() -> U64 { 42 }\n"))
                .status
                .success()
        );
        assert!(
            run_dirt(
                &db,
                &["tee", "App.check_magic", "--kind", "law"],
                Some("law check_magic(x: U64) -> { (magic() == 42) == (x == x) }\n"),
            )
            .status
            .success()
        );
        assert!(run_dirt(&db, &["check"], None).status.success());

        // Now change Lib.magic to return 99 -> App.check_magic MUST rehash & fail!
        assert!(
            run_dirt(&db, &["tee", "Lib.magic", "--kind", "fn"], Some("fn magic() -> U64 { 99 }\n"))
                .status
                .success()
        );
        let chk = run_dirt(&db, &["check"], None);
        assert!(!chk.status.success(), "P0 #5: changing Lib.magic must invalidate App.check_magic!");
    }

    // --- P1 #6: Conditional proof inside call argument gets proved_under label ---
    {
        let db = base.join("p1_6_cond_label.db");
        assert!(run_dirt(&db, &["init"], None).status.success());
        assert!(run_dirt(&db, &["branch", "create", "dev"], None).status.success());
        assert!(run_dirt(&db, &["branch", "switch", "dev"], None).status.success());
        let batch = r#"
effect Clock {
    fn now() -> U64;
}

layer Fixed : Clock {
    fn now() -> U64 { 10 }
}

fn id(x: U64) -> U64 { x }

law nested_provide(x: U64) -> {
    id(provide { Fixed } { Clock.now() }) == 10
}
"#;
        assert!(run_dirt(&db, &["tee", "--ns", "App"], Some(batch)).status.success());
        let chk = run_dirt(&db, &["check"], None);
        assert!(chk.status.success(), "{}", String::from_utf8_lossy(&chk.stderr));
        let out = String::from_utf8_lossy(&chk.stdout);
        assert!(out.contains("proved_under(App.Fixed)"), "P1 #6: must record nested layer: {}", out);
    }

    // --- P1 #7: Batch tee is atomic (invalid 2nd decl commits NOTHING) ---
    {
        let db = base.join("p1_7_atomic_batch.db");
        assert!(run_dirt(&db, &["init"], None).status.success());
        assert!(run_dirt(&db, &["branch", "create", "dev"], None).status.success());
        assert!(run_dirt(&db, &["branch", "switch", "dev"], None).status.success());
        let bad_batch = r#"
fn valid_first(x: U64) -> U64 { x }

error BadErr : NotARealRootKind {
    code: U64,
}
"#;
        let res = run_dirt(&db, &["tee", "--ns", "App"], Some(bad_batch));
        assert!(!res.status.success(), "P1 #7: invalid batch must fail");
        let ls = run_dirt(&db, &["ls"], None);
        assert!(
            !String::from_utf8_lossy(&ls.stdout).contains("App.valid_first"),
            "P1 #7: valid_first must NOT be partially committed!"
        );
    }

    // --- P1 #8: Secret projection redaction & record rejection ---
    {
        let db = base.join("p1_8_secret.db");
        let rep = base.join("secret.replay");
        assert!(run_dirt(&db, &["init"], None).status.success());
        assert!(run_dirt(&db, &["branch", "create", "dev"], None).status.success());
        assert!(run_dirt(&db, &["branch", "switch", "dev"], None).status.success());
        assert!(
            run_dirt(
                &db,
                &["tee", "App.ApiKey", "--kind", "struct"],
                Some("@secret\nstruct ApiKey { raw: String }\n"),
            )
            .status
            .success()
        );
        let ev = run_dirt(&db, &["eval", "ApiKey { raw: \"sk_live_999\" }.raw"], None);
        assert!(ev.status.success(), "{}", String::from_utf8_lossy(&ev.stderr));
        let out = String::from_utf8_lossy(&ev.stdout);
        assert!(out.contains("<redacted>"), "P1 #8: projected secret field must stay redacted: {}", out);
        assert!(!out.contains("sk_live_999"));

        let rec = run_dirt(&db, &["record", "ApiKey { raw: \"sk_live_999\" }", "-o", rep.to_str().unwrap()], None);
        assert!(!rec.status.success(), "P1 #8: recording @secret expression must be rejected!");
        assert!(String::from_utf8_lossy(&rec.stderr).contains("SecretRecordingForbidden"));
    }

    // --- P1 #9: Replay rejects tampered op, missing snapshot, or leftover events ---
    {
        let db = base.join("p1_9_replay.db");
        let rep = base.join("bad.replay");
        assert!(run_dirt(&db, &["init"], None).status.success());
        assert!(run_dirt(&db, &["branch", "create", "dev"], None).status.success());
        assert!(run_dirt(&db, &["branch", "switch", "dev"], None).status.success());
        let batch = r#"
effect Clock { fn now() -> U64; }
layer Fixed : Clock { fn now() -> U64 { 100 } }
fn read_t() -> U64 needs { Clock } { Clock.now() }
"#;
        assert!(run_dirt(&db, &["tee", "--ns", "App"], Some(batch)).status.success());
        assert!(
            run_dirt(&db, &["record", "provide { Fixed } { read_t() }", "-o", rep.to_str().unwrap()], None)
                .status
                .success()
        );
        // Append an extra unconsumed effect event -> replay MUST fail with ReplayDiverged!
        let mut content = std::fs::read_to_string(&rep).unwrap();
        content.push_str("effect: App.Clock.now |  => u64:200\n");
        std::fs::write(&rep, content).unwrap();
        let bad_rep = run_dirt(&db, &["replay", rep.to_str().unwrap()], None);
        assert!(!bad_rep.status.success(), "P1 #9: leftover replay events must fail!");
        assert!(String::from_utf8_lossy(&bad_rep.stderr).contains("ReplayDiverged"));
    }

    // --- P1 #10: U8.wrap_add(1) == 0 at 255 works identically in eval & C codegen, and String == uses dirt_str_eq ---
    {
        let db = base.join("p1_10_u8_str.db");
        assert!(run_dirt(&db, &["init"], None).status.success());
        assert!(run_dirt(&db, &["branch", "create", "dev"], None).status.success());
        assert!(run_dirt(&db, &["branch", "switch", "dev"], None).status.success());
        let batch = r#"
fn wrap_u8(x: U8) -> Bool {
    x.wrap_add(1) == 0
}

fn eq_str(a: String, b: String) -> Bool {
    a == b
}
"#;
        assert!(run_dirt(&db, &["tee", "--ns", "App"], Some(batch)).status.success());
        let ev = run_dirt(&db, &["eval", "wrap_u8(255)"], None);
        assert!(ev.status.success(), "{}", String::from_utf8_lossy(&ev.stderr));
        assert_eq!(String::from_utf8_lossy(&ev.stdout).trim(), "true", "P1 #10: U8(255).wrap_add(1) == 0 must be true");

        let dump_c = run_dirt(&db, &["dump", "--c"], None);
        assert!(dump_c.status.success(), "{}", String::from_utf8_lossy(&dump_c.stderr));
        let c_out = String::from_utf8_lossy(&dump_c.stdout);
        assert!(c_out.contains("(uint8_t)((uint8_t)(x) + (uint8_t)(1ULL))"), "P1 #10: C must cast to uint8_t: {}", c_out);
        assert!(c_out.contains("dirt_str_eq(a, b)"), "P1 #10: C must use content-based dirt_str_eq: {}", c_out);
    }

    // --- P1 #11: `?` short-circuits enclosing `let` instead of continuing ---
    {
        let db = base.join("p1_11_try.db");
        assert!(run_dirt(&db, &["init"], None).status.success());
        assert!(run_dirt(&db, &["branch", "create", "dev"], None).status.success());
        assert!(run_dirt(&db, &["branch", "switch", "dev"], None).status.success());
        let batch = r#"
error Boom : InvalidInput {}

fn fail_now() -> Result<U64, Boom> {
    Result::Err(Boom {})
}

fn caller() -> Result<Bool, Boom> {
    let x = fail_now()?;
    Result::Ok(x == 0)
}
"#;
        assert!(run_dirt(&db, &["tee", "--ns", "App"], Some(batch)).status.success());
        let ev = run_dirt(&db, &["eval", "caller()"], None);
        assert!(ev.status.success(), "{}", String::from_utf8_lossy(&ev.stderr));
        let out = String::from_utf8_lossy(&ev.stdout);
        assert!(
            out.contains("Result::Err(App.Boom)"),
            "P1 #11: `?` must short-circuit and return Err, got: {}",
            out
        );
    }

    let _ = std::fs::remove_dir_all(&base);
}
