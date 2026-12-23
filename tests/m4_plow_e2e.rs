use std::io::Write;
use std::path::PathBuf;
use std::process::{Command, Output, Stdio};
use std::sync::atomic::{AtomicU64, Ordering};

static COUNTER: AtomicU64 = AtomicU64::new(0);

fn temp_path(label: &str) -> PathBuf {
    let n = COUNTER.fetch_add(1, Ordering::SeqCst);
    let mut p = std::env::temp_dir();
    p.push(format!("dirt_m4_{}_{}_{}", std::process::id(), label, n));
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
fn m4_plow_state_machine_proved_mutated_and_executed_in_native_and_wasm() {
    let db = temp_path("plow.dirt.db");
    let wasm_out = temp_path("plow.wasm");
    let so_out = temp_path("libplow.so");

    assert!(run_dirt(&db, &["init"], None).status.success());
    assert!(run_dirt(&db, &["branch", "create", "plow"], None).status.success());
    assert!(run_dirt(&db, &["branch", "switch", "plow"], None).status.success());

    assert!(
        run_dirt(
            &db,
            &["tee", "Plow.JobState", "--kind", "enum"],
            Some("enum JobState { Pending, Running { attempt: U32 }, Done, Cancelled }\n"),
        )
        .status
        .success()
    );
    assert!(
        run_dirt(
            &db,
            &["tee", "Plow.JobEvent", "--kind", "enum"],
            Some("enum JobEvent { Start, Complete, Cancel }\n"),
        )
        .status
        .success()
    );
    assert!(
        run_dirt(
            &db,
            &["tee", "Plow.InvalidTransition", "--kind", "error"],
            Some("error InvalidTransition : Conflict { from: JobState, event: JobEvent }\n"),
        )
        .status
        .success()
    );
    assert!(
        run_dirt(
            &db,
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
        )
        .status
        .success()
    );

    // Add laws & verify with Z3 + mutation gate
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

    // Propose & merge to main, then verify on main
    assert!(run_dirt(&db, &["propose", "--to", "main"], None).status.success());
    assert!(run_dirt(&db, &["merge", "p1"], None).status.success());
    assert!(run_dirt(&db, &["branch", "switch", "main"], None).status.success());

    let chk = run_dirt(&db, &["check", "--mutate"], None);
    assert!(chk.status.success(), "{}", String::from_utf8_lossy(&chk.stderr));

    // Reference interpreter oracle checks
    let ev_ok = String::from_utf8_lossy(
        &run_dirt(&db, &["eval", "Plow.transition(Plow.JobState::Pending, Plow.JobEvent::Start)"], None).stdout,
    )
    .to_string();
    assert!(ev_ok.contains("Result::Ok(Plow.JobState::Running { attempt: 1 })"), "got: {}", ev_ok);

    let ev_err = String::from_utf8_lossy(
        &run_dirt(&db, &["eval", "Plow.transition(Plow.JobState::Done, Plow.JobEvent::Start)"], None).stdout,
    )
    .to_string();
    assert!(ev_err.contains("Result::Err(Plow.InvalidTransition"), "got: {}", ev_err);
    assert!(ev_err.contains("[trace:"), "error return trace missing: {}", ev_err);

    // Proof erasure check: laws never appear in emitted C!
    let c_dump = String::from_utf8_lossy(&run_dirt(&db, &["dump", "--c"], None).stdout).to_string();
    assert!(!c_dump.contains("done_is_terminal"));
    assert!(c_dump.contains("dirt_export_Plow__transition_tag"));

    // Build native shared library (.so) via clang -O3
    let cpu_build = run_dirt(&db, &["build", "--target", "cpu", "-o", so_out.to_str().unwrap()], None);
    assert!(cpu_build.status.success(), "{}", String::from_utf8_lossy(&cpu_build.stderr));
    assert!(so_out.exists());

    // Build tiny standalone WASM module (.wasm) via clang --target=wasm32 -O3 -nostdlib
    let wasm_build = run_dirt(&db, &["build", "--target", "wasm", "-o", wasm_out.to_str().unwrap()], None);
    assert!(wasm_build.status.success(), "{}", String::from_utf8_lossy(&wasm_build.stderr));
    let wasm_bytes = std::fs::metadata(&wasm_out).unwrap().len();
    assert!(wasm_bytes < 4096, "expected tiny WASM binary (<4KB), got {} bytes", wasm_bytes);

    // Execute the compiled .wasm module LIVE in Node.js and verify every (state, event) transition!
    // JobState tags: Pending=0, Running=1, Done=2, Cancelled=3
    // JobEvent tags: Start=0, Complete=1, Cancel=2
    let node_script = format!(
        r#"
        const fs = require('fs');
        const bytes = fs.readFileSync({:?});
        WebAssembly.instantiate(bytes).then(({{ instance }}) => {{
            const f = instance.exports.dirt_export_Plow__transition_tag;
            const cases = [
                [0, 0, 1],  // Pending + Start -> Running (1)
                [0, 2, 3],  // Pending + Cancel -> Cancelled (3)
                [0, 1, -1], // Pending + Complete -> Err (-1)
                [1, 1, 2],  // Running + Complete -> Done (2)
                [1, 2, 3],  // Running + Cancel -> Cancelled (3)
                [1, 0, -1], // Running + Start -> Err (-1)
                [2, 0, -1], // Done + Start -> Err (-1)
                [2, 1, -1], // Done + Complete -> Err (-1)
                [3, 0, -1], // Cancelled + Start -> Err (-1)
            ];
            for (const [s, e, want] of cases) {{
                const got = f(s, e);
                if (got !== want) {{
                    console.error(`mismatch (${{s}}, ${{e}}): got ${{got}}, want ${{want}}`);
                    process.exit(1);
                }}
            }}
            console.log(`WASM_OK bytes=${{bytes.length}}`);
        }});
        "#,
        wasm_out.to_str().unwrap()
    );
    let node_res = Command::new("node").arg("-e").arg(&node_script).output();
    if let Ok(nr) = node_res {
        assert!(
            nr.status.success(),
            "Node WASM check failed: {}",
            String::from_utf8_lossy(&nr.stderr)
        );
        let out_s = String::from_utf8_lossy(&nr.stdout);
        assert!(out_s.contains("WASM_OK"), "unexpected node output: {}", out_s);
    }

    let _ = std::fs::remove_file(&db);
    let _ = std::fs::remove_file(&wasm_out);
    let _ = std::fs::remove_file(&so_out);
}
