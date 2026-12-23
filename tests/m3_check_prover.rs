use std::io::Write;
use std::path::PathBuf;
use std::process::{Command, Output, Stdio};
use std::sync::atomic::{AtomicU64, Ordering};

static COUNTER: AtomicU64 = AtomicU64::new(0);

fn temp_db(label: &str) -> PathBuf {
    let n = COUNTER.fetch_add(1, Ordering::SeqCst);
    let mut p = std::env::temp_dir();
    p.push(format!("dirt_m3_{}_{}_{}.dirt.db", std::process::id(), label, n));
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

fn seed_plow_state_machine(db: &PathBuf) {
    assert!(run_dirt(db, &["init"], None).status.success());
    assert!(run_dirt(db, &["branch", "create", "plow"], None).status.success());
    assert!(run_dirt(db, &["branch", "switch", "plow"], None).status.success());

    assert!(
        run_dirt(
            db,
            &["tee", "Plow.JobState", "--kind", "enum"],
            Some("enum JobState { Pending, Running { attempt: U32 }, Done, Cancelled }\n"),
        )
        .status
        .success()
    );
    assert!(
        run_dirt(
            db,
            &["tee", "Plow.JobEvent", "--kind", "enum"],
            Some("enum JobEvent { Start, Complete, Cancel }\n"),
        )
        .status
        .success()
    );
    assert!(
        run_dirt(
            db,
            &["tee", "Plow.InvalidTransition", "--kind", "error"],
            Some("error InvalidTransition : Conflict { from: JobState, event: JobEvent }\n"),
        )
        .status
        .success()
    );
    let out = run_dirt(
        db,
        &["tee", "Plow.transition", "--kind", "fn"],
        Some(
            r#"@export
fn transition(state: JobState, event: JobEvent) -> Result<JobState, InvalidTransition> {
    match state {
        JobState::Done => Result::Err(InvalidTransition { from: JobState::Done, event }),
        JobState::Cancelled => Result::Err(InvalidTransition { from: JobState::Cancelled, event }),
        JobState::Pending => match event {
            JobEvent::Start => Result::Ok(JobState::Running { attempt: 1 }),
            JobEvent::Cancel => Result::Ok(JobState::Cancelled),
            JobEvent::Complete => Result::Err(InvalidTransition { from: JobState::Pending, event }),
        },
        JobState::Running { attempt } => match event {
            JobEvent::Complete => Result::Ok(JobState::Done),
            JobEvent::Cancel => Result::Ok(JobState::Cancelled),
            JobEvent::Start => Result::Err(InvalidTransition { from: JobState::Running { attempt }, event }),
        },
    }
}
"#,
        ),
    );
    assert!(out.status.success(), "{}", String::from_utf8_lossy(&out.stderr));
}

#[test]
fn m3_z3_proves_plow_laws_caches_verdicts_and_runs_mutation_gate() {
    let db = temp_db("plow_z3");
    seed_plow_state_machine(&db);

    // Add 3 real state-machine laws
    assert!(
        run_dirt(
            &db,
            &["tee", "Plow.done_is_terminal", "--kind", "law"],
            Some(
                r#"law done_is_terminal(event: JobEvent) -> {
    match transition(JobState::Done, event) {
        Result::Err(_) => true,
        Result::Ok(_) => false,
    } == true
}
"#,
            ),
        )
        .status
        .success()
    );
    assert!(
        run_dirt(
            &db,
            &["tee", "Plow.cancelled_is_terminal", "--kind", "law"],
            Some(
                r#"law cancelled_is_terminal(event: JobEvent) -> {
    match transition(JobState::Cancelled, event) {
        Result::Err(_) => true,
        Result::Ok(_) => false,
    } == true
}
"#,
            ),
        )
        .status
        .success()
    );
    assert!(
        run_dirt(
            &db,
            &["tee", "Plow.pending_start_runs", "--kind", "law"],
            Some(
                r#"law pending_start_runs(_u: Unit) -> {
    match transition(JobState::Pending, JobEvent::Start) {
        Result::Ok(s) => match s {
            JobState::Running { attempt } => attempt == 1,
            _ => false,
        },
        Result::Err(_) => false,
    } == true
}
"#,
            ),
        )
        .status
        .success()
    );

    // First check: Z3 proves all 3 laws!
    let out1 = run_dirt(&db, &["check"], None);
    assert!(out1.status.success(), "{}", String::from_utf8_lossy(&out1.stderr));
    let s1 = String::from_utf8_lossy(&out1.stdout);
    assert!(s1.contains("Plow.done_is_terminal,law,pass,z3"));
    assert!(s1.contains("Plow.cancelled_is_terminal,law,pass,z3"));
    assert!(s1.contains("Plow.pending_start_runs,law,pass,z3"));

    // Second check: hits verdict cache!
    let out2 = run_dirt(&db, &["check"], None);
    assert!(out2.status.success());
    assert!(String::from_utf8_lossy(&out2.stdout).contains("z3:cached"));

    // Weak laws (`Err(_)`) let swap_arms_0_1 survive — mutation gate catches WeakLaw!
    let weak_mut = run_dirt(&db, &["check", "--mutate"], None);
    assert!(!weak_mut.status.success());
    assert!(String::from_utf8_lossy(&weak_mut.stderr).contains("error: WeakLaw"));

    // Strengthen done_is_terminal to check the error's `from` field — now mutation gate kills ALL mutants!
    assert!(
        run_dirt(
            &db,
            &["tee", "Plow.done_is_terminal", "--kind", "law"],
            Some(
                r#"law done_is_terminal(event: JobEvent) -> {
    match transition(JobState::Done, event) {
        Result::Err(err) => err == InvalidTransition { from: JobState::Done, event },
        Result::Ok(_) => false,
    } == true
}
"#,
            ),
        )
        .status
        .success()
    );
    let mut_out = run_dirt(&db, &["check", "--mutate"], None);
    assert!(mut_out.status.success(), "{}", String::from_utf8_lossy(&mut_out.stderr));
    assert!(String::from_utf8_lossy(&mut_out.stdout).contains("Plow.transition,mutation,pass"));

    // False law is immediately falsified by Z3 with counterexample!
    assert!(
        run_dirt(
            &db,
            &["tee", "Plow.false_law", "--kind", "law"],
            Some(
                r#"law false_law(event: JobEvent) -> {
    match transition(JobState::Pending, event) {
        Result::Ok(_) => true,
        Result::Err(_) => false,
    } == true
}
"#,
            ),
        )
        .status
        .success()
    );
    let bad = run_dirt(&db, &["check"], None);
    assert!(!bad.status.success());
    assert!(String::from_utf8_lossy(&bad.stderr).contains("error: LawFalsified"));

    let _ = std::fs::remove_file(&db);
}

#[test]
fn m3_must_fail_soundness_suite() {
    let db = temp_db("soundness");
    seed_plow_state_machine(&db);

    // 1. Result<U64, String> rejected (Axiom A4)
    assert!(
        run_dirt(
            &db,
            &["tee", "Plow.bad_err", "--kind", "fn"],
            Some("fn bad_err(x: U64) -> Result<U64, String> { Result::Ok(x) }\n"),
        )
        .status
        .success()
    );
    let out = run_dirt(&db, &["check", "Plow.bad_err"], None);
    assert!(!out.status.success());
    assert!(String::from_utf8_lossy(&out.stderr).contains("error: NonErrorInResult"));

    // 2. U64 + U64 rejected (Axiom A4: no silent overflow)
    assert!(
        run_dirt(
            &db,
            &["tee", "Plow.bad_add", "--kind", "fn"],
            Some("fn bad_add(a: U64, b: U64) -> U64 { a + b }\n"),
        )
        .status
        .success()
    );
    let out = run_dirt(&db, &["check", "Plow.bad_add"], None);
    assert!(!out.status.success());
    assert!(String::from_utf8_lossy(&out.stderr).contains("error: ImplicitOverflowForbidden"));

    // 3. Non-exhaustive match on enum rejected
    assert!(
        run_dirt(
            &db,
            &["tee", "Plow.bad_match", "--kind", "fn"],
            Some("fn bad_match(e: JobEvent) -> Bool { match e { JobEvent::Start => true } }\n"),
        )
        .status
        .success()
    );
    let out = run_dirt(&db, &["check", "Plow.bad_match"], None);
    assert!(!out.status.success());
    assert!(String::from_utf8_lossy(&out.stderr).contains("error: NonExhaustiveMatch"));

    // 4. Non-terminating self-recursion rejected
    assert!(
        run_dirt(
            &db,
            &["tee", "Plow.bad_loop", "--kind", "fn"],
            Some("fn bad_loop(n: Nat) -> Nat { bad_loop(n) }\n"),
        )
        .status
        .success()
    );
    let out = run_dirt(&db, &["check", "Plow.bad_loop"], None);
    assert!(!out.status.success());
    assert!(String::from_utf8_lossy(&out.stderr).contains("error: NonTerminatingRecursion"));

    // 5. Dropped Result rejected
    assert!(
        run_dirt(
            &db,
            &["tee", "Plow.bad_drop", "--kind", "fn"],
            Some("fn bad_drop(s: JobState, e: JobEvent) -> Bool { let _x = transition(s, e); true }\n"),
        )
        .status
        .success()
    );
    let out = run_dirt(&db, &["check", "Plow.bad_drop"], None);
    assert!(!out.status.success());
    assert!(String::from_utf8_lossy(&out.stderr).contains("error: DroppedResult"));

    // 6. ?hole in fn reports expected type & scope cleanly
    assert!(
        run_dirt(
            &db,
            &["tee", "Plow.with_hole", "--kind", "fn"],
            Some("fn with_hole(e: JobEvent) -> Bool { ?todo }\n"),
        )
        .status
        .success()
    );
    let out = run_dirt(&db, &["check", "Plow.with_hole"], None);
    assert!(out.status.success());
    let hole_s = String::from_utf8_lossy(&out.stdout);
    assert!(hole_s.contains("hole: ?todo"));
    assert!(hole_s.contains("expected: Bool"));

    let _ = std::fs::remove_file(&db);
}

#[test]
fn m3_astra_soundness_regressions() {
    let db = temp_db("astra_regressions");
    seed_plow_state_machine(&db);

    // P0 #2: U8 wrap_add(1) > x MUST be falsified (x = 255 wraps to 0!)
    assert!(
        run_dirt(
            &db,
            &["tee", "Plow.bad_u8_wrap", "--kind", "law"],
            Some("law bad_u8_wrap(x: U8) -> { (x.wrap_add(1) > x) == true }\n"),
        )
        .status
        .success()
    );
    let out = run_dirt(&db, &["check", "Plow.bad_u8_wrap"], None);
    assert!(!out.status.success());
    assert!(String::from_utf8_lossy(&out.stderr).contains("error: LawFalsified"));

    // P0 #4: Incomplete U8 match MUST fail NonExhaustiveMatch
    assert!(
        run_dirt(
            &db,
            &["tee", "Plow.bad_u8_match", "--kind", "law"],
            Some("law bad_u8_match(x: U8) -> { match x { 0 => true } == true }\n"),
        )
        .status
        .success()
    );
    let out = run_dirt(&db, &["check", "Plow.bad_u8_match"], None);
    assert!(!out.status.success());
    assert!(String::from_utf8_lossy(&out.stderr).contains("error: NonExhaustiveMatch"));

    // P0 #6: String "\\u{41}" == "A" MUST be falsified in Z3!
    assert!(
        run_dirt(
            &db,
            &["tee", "Plow.bad_str_esc", "--kind", "law"],
            Some("law bad_str_esc(_u: Unit) -> { \"\\\\u{41}\" == \"A\" }\n"),
        )
        .status
        .success()
    );
    let out = run_dirt(&db, &["check", "Plow.bad_str_esc"], None);
    assert!(!out.status.success());
    assert!(String::from_utf8_lossy(&out.stderr).contains("error: LawFalsified"));

    // P1 #7: Orphan bogus proof MUST fail OrphanProof
    assert!(
        run_dirt(
            &db,
            &["tee", "Plow.nonsense", "--kind", "proof"],
            Some("proof nonsense(x: Bool) { false }\n"),
        )
        .status
        .success()
    );
    let out = run_dirt(&db, &["check", "Plow.nonsense"], None);
    assert!(!out.status.success());
    assert!(String::from_utf8_lossy(&out.stderr).contains("error: OrphanProof"));

    // P1 #8a: U8 literal 256 MUST fail LiteralOutOfRange
    assert!(
        run_dirt(
            &db,
            &["tee", "Plow.bad_u8_lit", "--kind", "fn"],
            Some("fn bad_u8_lit() -> U8 { 256 }\n"),
        )
        .status
        .success()
    );
    let out = run_dirt(&db, &["check", "Plow.bad_u8_lit"], None);
    assert!(!out.status.success());
    assert!(String::from_utf8_lossy(&out.stderr).contains("error: LiteralOutOfRange"));

    // P1 #8b: Option::None as Bool MUST fail TypeMismatch
    assert!(
        run_dirt(
            &db,
            &["tee", "Plow.bad_none", "--kind", "fn"],
            Some("fn bad_none() -> Bool { Option::None }\n"),
        )
        .status
        .success()
    );
    let out = run_dirt(&db, &["check", "Plow.bad_none"], None);
    assert!(!out.status.success());
    assert!(String::from_utf8_lossy(&out.stderr).contains("error: TypeMismatch"));

    // P1 #8c: `r?` in non-Result fn MUST fail InvalidTry
    assert!(
        run_dirt(
            &db,
            &["tee", "Plow.bad_try", "--kind", "fn"],
            Some("fn bad_try(r: Result<Bool, InvalidTransition>) -> Bool { r? }\n"),
        )
        .status
        .success()
    );
    let out = run_dirt(&db, &["check", "Plow.bad_try"], None);
    assert!(!out.status.success());
    assert!(String::from_utf8_lossy(&out.stderr).contains("error: InvalidTry"));

    // P1 #9: Qualified self-recursion MUST fail NonTerminatingRecursion
    assert!(
        run_dirt(
            &db,
            &["tee", "Plow.bad_qloop", "--kind", "fn"],
            Some("fn bad_qloop(n: Nat) -> Nat { Plow.bad_qloop(n) }\n"),
        )
        .status
        .success()
    );
    let out = run_dirt(&db, &["check", "Plow.bad_qloop"], None);
    assert!(!out.status.success());
    assert!(String::from_utf8_lossy(&out.stderr).contains("error: NonTerminatingRecursion"));

    let _ = std::fs::remove_file(&db);
}
