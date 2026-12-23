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

/// Stage 3 E2E: `Rewrite` + `define-fun-rec` inductive verification, `@budget(N)` enforcement,
/// Perceus in-place reuse verification in compiled C, multi-agent `sync`, `diff --pr`,
/// live `dirt lsp`, and live `dirt mcp`.
#[test]
fn stage3_rewrite_budget_perceus_sync_lsp_and_mcp() {
    let ts = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_nanos();
    let base = std::env::temp_dir().join(format!("dirt_stage3_{}", ts));
    std::fs::create_dir_all(&base).unwrap();
    let db1 = base.join("agent1.db");
    let db2 = base.join("agent2.db");

    assert!(run_dirt(&db1, &["init"], None).status.success());
    assert!(run_dirt(&db1, &["branch", "create", "s3"], None).status.success());
    assert!(run_dirt(&db1, &["branch", "switch", "s3"], None).status.success());

    // 1. Recursive ADT + Rewrite + @budget(N)
    let src = r#"
enum Peano {
    Zero,
    Succ { prev: Box<Peano> },
}

fn peano_is_zero(n: Peano) -> Bool {
    match n {
        Peano::Zero => true,
        Peano::Succ { prev } => false,
    }
}

law rewrite_zero_law(x: U64) -> {
    (rewrite {==} in x) == x
}

@budget(2)
fn over_budget(x: U64) -> U64 {
    let a = x.wrap_add(1);
    let b = a.wrap_add(1);
    b.wrap_add(1)
}

@export
fn push_three() -> U64 {
    let a = Array::new().push(1).push(2).push(3);
    a.len()
}
"#;
    let t = run_dirt(&db1, &["tee", "--ns", "S3"], Some(src));
    assert!(t.status.success(), "{}", String::from_utf8_lossy(&t.stderr));
    let chk = run_dirt(&db1, &["check"], None);
    assert!(chk.status.success(), "{}", String::from_utf8_lossy(&chk.stderr));
    assert!(String::from_utf8_lossy(&chk.stdout).contains("S3.rewrite_zero_law,law,pass,z3"));

    // 2. Verify @budget(2) triggers BudgetExceeded at runtime!
    let ev_b = run_dirt(&db1, &["eval", "S3.over_budget(10)"], None);
    assert!(!ev_b.status.success());
    assert!(
        String::from_utf8_lossy(&ev_b.stderr).contains("BudgetExceeded"),
        "{}",
        String::from_utf8_lossy(&ev_b.stderr)
    );

    // 3. Verify Perceus in-place reuse in compiled C (`dirt_rt_reuse_count() == 3`, `dirt_rt_alloc_count() == 1`)!
    let c_dump = run_dirt(&db1, &["dump", "--c"], None);
    assert!(c_dump.status.success());
    let shared_so = base.join("s3_perceus.so");
    let bld = run_dirt(&db1, &["build", "--target", "cpu", "-o", shared_so.to_str().unwrap()], None);
    assert!(bld.status.success(), "{}", String::from_utf8_lossy(&bld.stderr));
    // Compile tiny C driver linking against s3_perceus.so to assert Perceus reuse count == 3!
    let driver_c = base.join("driver.c");
    let driver_bin = base.join("driver.bin");
    std::fs::write(
        &driver_c,
        r#"
#include <stdint.h>
#include <stdio.h>
extern uint64_t S3__push_three(void);
extern uint64_t dirt_rt_alloc_count(void);
extern uint64_t dirt_rt_reuse_count(void);
int main(void) {
  uint64_t len = S3__push_three();
  printf("len=%llu alloc=%llu reuse=%llu\n",
    (unsigned long long)len,
    (unsigned long long)dirt_rt_alloc_count(),
    (unsigned long long)dirt_rt_reuse_count());
  return 0;
}
"#,
    )
    .unwrap();
    let cc = Command::new("clang")
        .args([
            "-O3",
            driver_c.to_str().unwrap(),
            shared_so.to_str().unwrap(),
            "-Wl,-rpath",
            base.to_str().unwrap(),
            "-o",
            driver_bin.to_str().unwrap(),
        ])
        .output()
        .unwrap();
    assert!(cc.status.success(), "{}", String::from_utf8_lossy(&cc.stderr));
    let drv_out = Command::new(&driver_bin).output().unwrap();
    assert_eq!(
        String::from_utf8_lossy(&drv_out.stdout).trim(),
        "len=3 alloc=1 reuse=3",
        "Perceus in-place reuse must reuse the single DirtArray allocation 3 times!"
    );

    // 4. PR diff summary (`dirt diff --pr main s3`)
    let pr = run_dirt(&db1, &["diff", "--pr", "main", "s3"], None);
    assert!(pr.status.success(), "{}", String::from_utf8_lossy(&pr.stderr));
    let pr_out = String::from_utf8_lossy(&pr.stdout);
    assert!(pr_out.contains("pr_summary: main -> s3"), "{}", pr_out);
    assert!(pr_out.contains("law_changes: 1"), "{}", pr_out);

    // 5. Multi-agent DB sync (`dirt sync agent1.db` into `agent2.db`)
    assert!(run_dirt(&db2, &["init"], None).status.success());
    let sync = run_dirt(&db2, &["sync", db1.to_str().unwrap()], None);
    assert!(sync.status.success(), "{}", String::from_utf8_lossy(&sync.stderr));
    let sync_out = String::from_utf8_lossy(&sync.stdout);
    assert!(sync_out.contains("synced_branches: 1"), "{}", sync_out);
    assert!(run_dirt(&db2, &["branch", "switch", "remote/s3"], None).status.success());
    let ls2 = run_dirt(&db2, &["ls"], None);
    assert!(String::from_utf8_lossy(&ls2.stdout).contains("S3.push_three"));

    // 6. Live `dirt lsp` test (initialize + workspace/symbol + shutdown + exit)
    let init_msg = r#"{"jsonrpc":"2.0","id":1,"method":"initialize","params":{}}"#;
    let sym_msg = r#"{"jsonrpc":"2.0","id":2,"method":"workspace/symbol","params":{"query":""}}"#;
    let shut_msg = r#"{"jsonrpc":"2.0","id":3,"method":"shutdown","params":null}"#;
    let exit_msg = r#"{"jsonrpc":"2.0","method":"exit","params":null}"#;
    let lsp_in = format!(
        "Content-Length: {}\r\n\r\n{}Content-Length: {}\r\n\r\n{}Content-Length: {}\r\n\r\n{}Content-Length: {}\r\n\r\n{}",
        init_msg.len(), init_msg,
        sym_msg.len(), sym_msg,
        shut_msg.len(), shut_msg,
        exit_msg.len(), exit_msg,
    );
    let lsp = run_dirt(&db1, &["lsp"], Some(&lsp_in));
    assert!(lsp.status.success(), "{}", String::from_utf8_lossy(&lsp.stderr));
    let lsp_out = String::from_utf8_lossy(&lsp.stdout);
    assert!(lsp_out.contains("\"dirt-lsp\""), "{}", lsp_out);
    assert!(lsp_out.contains("S3.push_three"), "{}", lsp_out);

    // 7. Live `dirt mcp` test (initialize + tools/list + tools/call dirt_ls)
    let mcp_in = concat!(
        "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{}}\n",
        "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\",\"params\":{}}\n",
        "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\",\"params\":{\"name\":\"dirt_ls\"}}\n",
    );
    let mcp = run_dirt(&db1, &["mcp"], Some(mcp_in));
    assert!(mcp.status.success(), "{}", String::from_utf8_lossy(&mcp.stderr));
    let mcp_out = String::from_utf8_lossy(&mcp.stdout);
    assert!(mcp_out.contains("\"dirt-mcp\""), "{}", mcp_out);
    assert!(mcp_out.contains("S3.push_three"), "{}", mcp_out);

    let _ = std::fs::remove_dir_all(&base);
}
