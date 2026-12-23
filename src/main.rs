mod ast;
mod bundle;
mod check;
mod codegen;
mod core_ir;
mod db;
mod eval;
mod format;
mod guide;
mod lsp_mcp;
mod parser;
mod pkg;
mod prover;
mod schema;
mod sexpr;
mod tasks;
mod validate;

use std::io::{self, Read};
use std::path::PathBuf;
use std::process;

use clap::{Parser, Subcommand};

use crate::db::DirtDb;
use crate::format::yaml_error;
use crate::validate::DirtError;

#[derive(Parser)]
#[command(name = "dirt", version, about = "DB-native, agent-first verified language")]
struct Cli {
    #[arg(long, global = true, default_value = ".dirt.db")]
    db: PathBuf,

    #[command(subcommand)]
    cmd: Cmd,
}

#[derive(Subcommand)]
enum Cmd {
    Init,
    Ls {
        prefix: Option<String>,
    },
    Cat {
        name: String,
        #[arg(long)]
        kind: Option<String>,
        #[arg(long)]
        hash: bool,
        #[arg(long)]
        why: bool,
    },
    Tee {
        name: Option<String>,
        #[arg(long)]
        ns: Option<String>,
        #[arg(long, default_value = "fn")]
        kind: String,
        #[arg(long, default_value = "")]
        sig: String,
        #[arg(long, default_value = "")]
        needs: String,
        #[arg(long, default_value = "")]
        errors: String,
        #[arg(long, default_value = "agent")]
        author: String,
        #[arg(long, default_value = "")]
        message: String,
    },
    Mv {
        old_name: String,
        new_name: String,
        #[arg(long, default_value = "agent")]
        author: String,
    },
    Rm {
        name: String,
        #[arg(long, default_value = "agent")]
        author: String,
    },
    Branch {
        #[command(subcommand)]
        action: Option<BranchAction>,
    },
    Diff {
        branch_a: String,
        branch_b: String,
        #[arg(long)]
        pr: bool,
    },
    Log {
        branch: Option<String>,
    },
    Propose {
        #[arg(long, default_value = "main")]
        to: String,
        #[arg(long)]
        refactor: bool,
    },
    Merge {
        proposal: String,
        #[arg(long, default_value = "agent")]
        author: String,
    },
    Find {
        #[arg(long)]
        kind: Option<String>,
        #[arg(long)]
        needs: Option<String>,
        #[arg(long)]
        dup: bool,
        #[arg(long)]
        complex: bool,
        #[arg(long)]
        unproved: bool,
        #[arg(long)]
        unused: bool,
    },
    Sql {
        query: String,
    },
    Dump {
        name: Option<String>,
        #[arg(long)]
        kind: Option<String>,
        #[arg(long)]
        ast: bool,
        #[arg(long)]
        norm: bool,
        #[arg(long)]
        ir: bool,
        #[arg(long)]
        c: bool,
    },
    Eval {
        expr: String,
    },
    Build {
        #[arg(long, default_value = "wasm")]
        target: String,
        #[arg(short = 'o', long)]
        out: PathBuf,
    },
    Tree {
        name: String,
        #[arg(long)]
        kind: Option<String>,
        #[arg(long)]
        reverse: bool,
    },
    Export {
        #[arg(long, default_value = "main")]
        branch: String,
        #[arg(long)]
        out: PathBuf,
    },
    Import {
        dir: PathBuf,
        #[arg(long, default_value = "agent")]
        author: String,
    },
    Check {
        name: Option<String>,
        #[arg(long)]
        mutate: bool,
    },
    Bundle {
        branch: String,
        #[arg(short = 'o', long)]
        out: PathBuf,
    },
    Pull {
        path: PathBuf,
        #[arg(long)]
        branch: Option<String>,
        #[arg(long, default_value = "agent")]
        author: String,
    },
    DiffRun {
        branch_a: String,
        branch_b: String,
        expr: String,
    },
    Test {
        #[arg(long)]
        replay: Option<String>,
        #[arg(long, default_value_t = 16)]
        trials: u64,
    },
    Errors {
        name: String,
    },
    Trace {
        expr: String,
    },
    Record {
        expr: String,
        #[arg(short = 'o', long)]
        out: PathBuf,
    },
    Replay {
        path: PathBuf,
    },
    Sync {
        remote_db: PathBuf,
        #[arg(long, default_value = "agent")]
        author: String,
    },
    Pkg {
        #[command(subcommand)]
        action: PkgAction,
    },
    Lsp,
    Mcp,
    Guide,
}

#[derive(Subcommand)]
enum BranchAction {
    Create { name: String },
    Switch { name: String },
    Delete { name: String },
}

#[derive(Subcommand)]
enum PkgAction {
    Publish {
        branch: String,
        #[arg(long)]
        registry: PathBuf,
    },
    Install {
        pkg_hash: String,
        #[arg(long)]
        registry: PathBuf,
        #[arg(long, default_value = "")]
        allow_needs: String,
        #[arg(long)]
        branch: Option<String>,
        #[arg(long, default_value = "agent")]
        author: String,
    },
}

fn run(cli: Cli) -> Result<String, DirtError> {
    match cli.cmd {
        Cmd::Init => DirtDb::init(&cli.db),
        Cmd::Guide => Ok(guide::render_guide()),
        Cmd::Ls { prefix } => DirtDb::open(&cli.db)?.ls(prefix.as_deref()),
        Cmd::Cat { name, kind, hash, why } => DirtDb::open(&cli.db)?.cat(&name, kind.as_deref(), hash, why),
        Cmd::Tee {
            name,
            ns,
            kind,
            sig,
            needs,
            errors,
            author,
            message,
        } => {
            let mut src = String::new();
            io::stdin()
                .read_to_string(&mut src)
                .map_err(|e| DirtError::new("IoFailed", e.to_string(), None))?;
            let db = DirtDb::open(&cli.db)?;
            if let Some(namespace) = ns {
                db.tee_batch(&namespace, &src, &author, &message)
            } else if let Some(n) = name {
                db.tee(&n, &kind, &src, &sig, &needs, &errors, &author, &message)
            } else {
                Err(DirtError::new(
                    "InvalidInput",
                    "pass either `<Name>` or `--ns <Namespace>` for batch tee",
                    Some("example: dirt tee --ns Plow < defs.dirt"),
                ))
            }
        }
        Cmd::Mv {
            old_name,
            new_name,
            author,
        } => DirtDb::open(&cli.db)?.mv(&old_name, &new_name, &author),
        Cmd::Rm { name, author } => DirtDb::open(&cli.db)?.rm(&name, &author),
        Cmd::Branch { action } => {
            let db = DirtDb::open(&cli.db)?;
            match action {
                None => db.branch_list(),
                Some(BranchAction::Create { name }) => db.branch_create(&name),
                Some(BranchAction::Switch { name }) => db.branch_switch(&name),
                Some(BranchAction::Delete { name }) => db.branch_delete(&name),
            }
        }
        Cmd::Diff { branch_a, branch_b, pr } => {
            let db = DirtDb::open(&cli.db)?;
            if pr {
                db.diff_pr(&branch_a, &branch_b)
            } else {
                db.diff(&branch_a, &branch_b)
            }
        }
        Cmd::Log { branch } => DirtDb::open(&cli.db)?.log(branch.as_deref()),
        Cmd::Propose { to, refactor } => DirtDb::open(&cli.db)?.propose(&to, refactor),
        Cmd::Merge { proposal, author } => DirtDb::open(&cli.db)?.merge(&proposal, &author),
        Cmd::Find { kind, needs, dup, complex, unproved, unused } => {
            DirtDb::open(&cli.db)?.find(kind.as_deref(), needs.as_deref(), dup, complex, unproved, unused)
        }
        Cmd::Sql { query } => DirtDb::open(&cli.db)?.sql_query(&query),
        Cmd::Dump { name, kind, ast: _, norm, ir, c } => {
            let db = DirtDb::open(&cli.db)?;
            if c {
                db.dump_c()
            } else {
                let n = name.ok_or_else(|| DirtError::new("InvalidInput", "pass a def name or --c", None))?;
                if ir {
                    db.dump_ir(&n)
                } else if norm {
                    db.dump_norm(&n, kind.as_deref())
                } else {
                    db.dump_ast(&n, kind.as_deref())
                }
            }
        }
        Cmd::Eval { expr } => DirtDb::open(&cli.db)?.eval(&expr),
        Cmd::Build { target, out } => DirtDb::open(&cli.db)?.build(&target, &out),
        Cmd::Bundle { branch, out } => DirtDb::open(&cli.db)?.bundle_branch(&branch, &out),
        Cmd::Pull { path, branch, author } => DirtDb::open(&cli.db)?.pull_bundle(&path, branch.as_deref(), &author),
        Cmd::DiffRun { branch_a, branch_b, expr } => DirtDb::open(&cli.db)?.diff_run(&branch_a, &branch_b, &expr),
        Cmd::Test { replay, trials } => DirtDb::open(&cli.db)?.run_host_tests(replay.as_deref(), trials),
        Cmd::Errors { name } => DirtDb::open(&cli.db)?.errors_tree(&name),
        Cmd::Trace { expr } => DirtDb::open(&cli.db)?.trace_expr(&expr),
        Cmd::Record { expr, out } => DirtDb::open(&cli.db)?.record_run(&expr, &out),
        Cmd::Replay { path } => DirtDb::open(&cli.db)?.replay_run(&path),
        Cmd::Sync { remote_db, author } => DirtDb::open(&cli.db)?.sync_remote(&remote_db, &author),
        Cmd::Pkg { action } => {
            let db = DirtDb::open(&cli.db)?;
            match action {
                PkgAction::Publish { branch, registry } => pkg::pkg_publish(&db, &branch, &registry),
                PkgAction::Install {
                    pkg_hash,
                    registry,
                    allow_needs,
                    branch,
                    author,
                } => pkg::pkg_install(&db, &pkg_hash, &registry, &allow_needs, branch.as_deref(), &author),
            }
        }
        Cmd::Lsp => lsp_mcp::run_lsp(&cli.db),
        Cmd::Mcp => lsp_mcp::run_mcp(&cli.db),
        Cmd::Tree { name, kind, reverse } => DirtDb::open(&cli.db)?.tree(&name, kind.as_deref(), reverse),
        Cmd::Export { branch, out } => DirtDb::open(&cli.db)?.export_branch(&branch, &out),
        Cmd::Import { dir, author } => DirtDb::open(&cli.db)?.import_dir(&dir, &author),
        Cmd::Check { name, mutate } => DirtDb::open(&cli.db)?.check(name.as_deref(), mutate),
    }
}

fn main() {
    let cli = Cli::parse();
    match run(cli) {
        Ok(out) => print!("{}", out),
        Err(e) => {
            eprint!("{}", yaml_error(e.code, &e.detail, e.hint.as_deref()));
            process::exit(1);
        }
    }
}
