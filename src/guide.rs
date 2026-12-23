use crate::format::toon_table;
use crate::schema::{CANONICAL_ROOT_ERRORS, DEF_KINDS};

/// Prose-free, compiler-generated reference card (Axiom A2 & A5).
pub fn render_guide() -> String {
    let mut out = String::new();

    let casing_rows = vec![
        vec!["PascalCase".into(), "struct,enum,error,effect,layer,Namespace".into(), "Parser,ConfigErr,Fs".into()],
        vec!["snake_case".into(), "fn,law,proof,host_test,var,field".into(), "load_port,user_id".into()],
        vec!["SCREAMING_SNAKE".into(), "const".into(), "MAX_RETRIES".into()],
        vec!["_prefix".into(), "ignored_binding".into(), "_head".into()],
    ];
    out.push_str(&toon_table("casing", &["rule", "applies_to", "examples"], &casing_rows));
    out.push('\n');

    let kind_rows: Vec<Vec<String>> = DEF_KINDS.iter().map(|k| vec![(*k).to_string()]).collect();
    out.push_str(&toon_table("def_kinds", &["kind"], &kind_rows));
    out.push('\n');

    let err_rows: Vec<Vec<String>> = CANONICAL_ROOT_ERRORS
        .iter()
        .map(|e| vec![(*e).to_string()])
        .collect();
    out.push_str(&toon_table("root_errors", &["kind"], &err_rows));
    out.push('\n');

    let cli_rows = vec![
        vec!["init".into(), "dirt init".into()],
        vec!["ls".into(), "dirt ls [prefix]".into()],
        vec!["cat".into(), "dirt cat <Name[@vN]|Ns.*> [--kind K] [--why] [--hash]".into()],
        vec!["tee".into(), "dirt tee <Name> --kind <K> | dirt tee --ns <Ns> (batch)".into()],
        vec!["mv".into(), "dirt mv <Old> <New>".into()],
        vec!["rm".into(), "dirt rm <Name>".into()],
        vec!["find".into(), "dirt find [--kind K] [--needs E] [--dup] [--complex] [--unproved] [--unused]".into()],
        vec!["branch".into(), "dirt branch [create|switch|delete <Name>]".into()],
        vec!["diff".into(), "dirt diff [--pr] <BranchA> <BranchB>".into()],
        vec!["log".into(), "dirt log [branch]".into()],
        vec!["propose".into(), "dirt propose --to main [--refactor]".into()],
        vec!["merge".into(), "dirt merge <pN> (proof-gated on main)".into()],
        vec!["check".into(), "dirt check [Name] [--mutate]".into()],
        vec!["test".into(), "dirt test [--replay bt1_<hex>] [--trials N]".into()],
        vec!["errors".into(), "dirt errors <FnName>".into()],
        vec!["eval".into(), "dirt eval <Expr>".into()],
        vec!["trace".into(), "dirt trace <Expr>".into()],
        vec!["record".into(), "dirt record <Expr> -o <File>.replay".into()],
        vec!["replay".into(), "dirt replay <File>.replay".into()],
        vec!["dump".into(), "dirt dump <Name> [--ast|--norm|--ir] | dirt dump --c".into()],
        vec!["tree".into(), "dirt tree <Name> [--reverse]".into()],
        vec!["build".into(), "dirt build --target cpu|wasm|exe -o <Out>".into()],
        vec!["export".into(), "dirt export --branch <Name> --out <Dir>".into()],
        vec!["import".into(), "dirt import <Dir>".into()],
        vec!["bundle".into(), "dirt bundle <Branch> -o <File>.dirt.bundle".into()],
        vec!["pull".into(), "dirt pull <File>.dirt.bundle [--branch <Name>]".into()],
        vec!["sync".into(), "dirt sync <RemoteDb>".into()],
        vec!["pkg".into(), "dirt pkg publish|install <Branch|Hash> --registry <Dir> [--allow-needs E]".into()],
        vec!["lsp".into(), "dirt lsp".into()],
        vec!["mcp".into(), "dirt mcp".into()],
        vec!["diff-run".into(), "dirt diff-run <BranchA> <BranchB> <Expr>".into()],
        vec!["sql".into(), "dirt sql <read-only-query>".into()],
        vec!["guide".into(), "dirt guide".into()],
    ];
    out.push_str(&toon_table("cli", &["verb", "usage"], &cli_rows));
    out
}
