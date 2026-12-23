use std::collections::{BTreeMap, BTreeSet, HashMap, HashSet};
use std::io::Write;
use std::process::{Command, Stdio};

use crate::ast::{BinOp, Decl, Expr, ExprKind, MatchArm, Pattern, TypeExpr};
use crate::check::ModuleEnv;
use crate::sexpr::SExpr;
use crate::validate::DirtError;

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum ProofOutcome {
    ProvedZ3,
    ProvedUnder(String),
    ProvedManual,
    Falsified(String),
    Timeout,
}

#[derive(Debug, Clone)]
pub struct MutationReport {
    pub total_mutants: usize,
    pub killed: usize,
    pub survived: Vec<String>,
}

fn smt_ident(s: &str) -> String {
    s.replace('.', "__")
}

/// P0 #1 (Final Audit): Disjoint hygienic namespaces in SMT so local binders
/// can NEVER shadow functions, layer methods, or constructors!
fn smt_var(s: &str) -> String {
    format!("v__{}", smt_ident(s))
}

fn smt_fn(q: &str) -> String {
    format!("fn__{}", smt_ident(q))
}

fn smt_layer_method(lq: &str, method: &str) -> String {
    format!("lm__{}__{}", smt_ident(lq), method)
}

fn smt_enum_ctor(q: &str, variant: &str) -> String {
    format!("dt__{}__{}", smt_ident(q), variant)
}

/// P0 #3: Error unions are rejected cleanly instead of silently collapsing to the first member!
fn type_has_non_smt(ty: &TypeExpr) -> bool {
    match ty {
        TypeExpr::Named { name, args } => {
            matches!(name.as_str(), "Array" | "Map" | "Bytes" | "Tape")
                || args.iter().any(type_has_non_smt)
        }
        TypeExpr::ErrorUnion(us) => us.iter().any(type_has_non_smt),
    }
}

fn smt_type(ty: &TypeExpr, env: &ModuleEnv, ns: Option<&str>) -> Result<String, DirtError> {
    match ty {
        TypeExpr::Named { name, args } => match name.as_str() {
            "Bool" => Ok("Bool".to_string()),
            "U8" | "U32" | "U64" | "I64" | "Nat" => Ok("Int".to_string()),
            "Unit" => Ok("Int".to_string()),
            "String" => Ok("String".to_string()),
            "Box" if args.len() == 1 => smt_type(&args[0], env, ns),
            "Option" if args.len() == 1 => Ok(format!("Opt__{}", smt_type(&args[0], env, ns)?)),
            "Result" if args.len() == 2 => Ok(format!(
                "Res__{}__{}",
                smt_type(&args[0], env, ns)?,
                smt_type(&args[1], env, ns)?
            )),
            _ => Ok(smt_ident(&env.resolve_name(name, ns))),
        },
        TypeExpr::ErrorUnion(_) => Err(DirtError::new(
            "SmtUnsupported",
            "error union types are not yet supported in SMT proofs",
            Some("prove over a single concrete error type or add a manual proof"),
        )),
    }
}

fn smt_range_constraint(var: &str, ty: &TypeExpr) -> Option<String> {
    if let TypeExpr::Named { name, .. } = ty {
        match name.as_str() {
            "U8" => Some(format!("(and (>= {} 0) (< {} 256))", var, var)),
            "U32" => Some(format!("(and (>= {} 0) (< {} 4294967296))", var, var)),
            "U64" => Some(format!("(and (>= {} 0) (< {} 18446744073709551616))", var, var)),
            "Nat" => Some(format!("(>= {} 0)", var)),
            _ => None,
        }
    } else {
        None
    }
}

/// P0 #6: Unambiguous SMT-LIB2 string encoding (escapes `\` as `\u{5c}` so Dirt's `"\\u{41}"` is NEVER `"A"`!).
fn encode_smt_string(s: &str) -> String {
    let mut out = String::from("\"");
    for ch in s.chars() {
        match ch {
            '"' => out.push_str("\"\""),
            '\\' => out.push_str("\\u{5c}"),
            c if c.is_ascii_graphic() || c == ' ' => out.push(c),
            c => out.push_str(&format!("\\u{{{:x}}}", c as u32)),
        }
    }
    out.push('"');
    out
}

fn int_modulus_and_max(ty: &TypeExpr) -> Result<(&'static str, &'static str), DirtError> {
    if let TypeExpr::Named { name, .. } = ty {
        match name.as_str() {
            "U8" => Ok(("256", "255")),
            "U32" => Ok(("4294967296", "4294967295")),
            "U64" => Ok(("18446744073709551616", "18446744073709551615")),
            other => Err(DirtError::new(
                "SmtUnsupported",
                format!("unsigned arithmetic method unsupported for type '{}'", other),
                None,
            )),
        }
    } else {
        Err(DirtError::new("SmtUnsupported", "arithmetic receiver must be U8/U32/U64", None))
    }
}

fn infer_var_type(expr: &Expr, var_types: &HashMap<String, TypeExpr>, env: &ModuleEnv, ns: Option<&str>) -> Option<TypeExpr> {
    match &expr.kind {
        ExprKind::Var(v) => var_types.get(v).cloned(),
        ExprKind::Call { callee, .. } => {
            let q = env.resolve_name(callee, ns);
            if let Some(Decl::Fn { ret, .. }) = env.fns.get(&q) {
                Some(ret.clone())
            } else {
                None
            }
        }
        ExprKind::MethodCall { recv, method, .. } => {
            let rty = infer_var_type(recv, var_types, env, ns)?;
            match method.as_str() {
                "wrap_add" | "wrap_sub" | "sat_add" | "sat_sub" => Some(rty),
                "checked_add" | "checked_sub" => Some(TypeExpr::Named { name: "Option".into(), args: vec![rty] }),
                _ => None,
            }
        }
        _ => None,
    }
}

fn collect_used_res_opt(
    ty: &TypeExpr,
    env: &ModuleEnv,
    ns: Option<&str>,
    opts: &mut HashSet<String>,
    ress: &mut HashSet<(String, String)>,
) -> Result<(), DirtError> {
    match ty {
        TypeExpr::Named { name, args } => {
            if name == "Option" && args.len() == 1 {
                collect_used_res_opt(&args[0], env, ns, opts, ress)?;
                opts.insert(smt_type(&args[0], env, ns)?);
            } else if name == "Result" && args.len() == 2 {
                collect_used_res_opt(&args[0], env, ns, opts, ress)?;
                collect_used_res_opt(&args[1], env, ns, opts, ress)?;
                ress.insert((smt_type(&args[0], env, ns)?, smt_type(&args[1], env, ns)?));
            } else {
                for a in args {
                    collect_used_res_opt(a, env, ns, opts, ress)?;
                }
            }
        }
        TypeExpr::ErrorUnion(_) => {}
    }
    Ok(())
}

fn smt_expr(
    expr: &Expr,
    env: &ModuleEnv,
    ns: Option<&str>,
    expected: Option<&TypeExpr>,
    var_types: &HashMap<String, TypeExpr>,
    active_layers: &HashMap<String, String>,
    used_layers: &mut BTreeSet<String>,
) -> Result<String, DirtError> {
    match &expr.kind {
        ExprKind::Var(v) => Ok(smt_var(v)),
        ExprKind::LitBool(b) => Ok(if *b { "true".into() } else { "false".into() }),
        ExprKind::LitU64(n) => Ok(n.to_string()),
        ExprKind::LitI64(n) => Ok(if *n < 0 { format!("(- {})", -n) } else { n.to_string() }),
        ExprKind::LitStr(s) => Ok(encode_smt_string(s)),
        ExprKind::LitUnit => Ok("0".into()),
        ExprKind::Provide { layer, body } => {
            let lq = env.resolve_name(layer, ns);
            let (eff_name, _) = env.layers.get(&lq).ok_or_else(|| {
                DirtError::new("UnknownLayer", format!("unknown layer '{}'", layer), None)
            })?;
            let l_ns = lq.rsplit_once('.').map(|(p, _)| p);
            let eff_q = env.resolve_name(eff_name, l_ns);
            used_layers.insert(lq.clone());
            let mut next_layers = active_layers.clone();
            next_layers.insert(eff_q, lq);
            smt_expr(body, env, ns, expected, var_types, &next_layers, used_layers)
        }
        ExprKind::BinOp { op, lhs, rhs } => {
            let l = smt_expr(lhs, env, ns, None, var_types, active_layers, used_layers)?;
            let r = smt_expr(rhs, env, ns, None, var_types, active_layers, used_layers)?;
            let s = match op {
                BinOp::Eq => format!("(= {} {})", l, r),
                BinOp::Ne => format!("(not (= {} {}))", l, r),
                BinOp::Lt => format!("(< {} {})", l, r),
                BinOp::Le => format!("(<= {} {})", l, r),
                BinOp::Gt => format!("(> {} {})", l, r),
                BinOp::Ge => format!("(>= {} {})", l, r),
                BinOp::And => format!("(and {} {})", l, r),
                BinOp::Or => format!("(or {} {})", l, r),
                BinOp::Add => format!("(+ {} {})", l, r),
            };
            Ok(s)
        }
        ExprKind::MethodCall { recv, method, args } => {
            // P0 #2: Use exact receiver bit-width (U8/U32/U64), NEVER hardcoded U32!
            let rty = infer_var_type(recv, var_types, env, ns).ok_or_else(|| {
                DirtError::new("SmtUnsupported", "could not infer integer bit-width for arithmetic method", None)
            })?;
            let (modulus, max_val) = int_modulus_and_max(&rty)?;
            let r = smt_expr(recv, env, ns, Some(&rty), var_types, active_layers, used_layers)?;
            let a = smt_expr(&args[0], env, ns, Some(&rty), var_types, active_layers, used_layers)?;
            match method.as_str() {
                "wrap_add" => Ok(format!("(mod (+ {} {}) {})", r, a, modulus)),
                "wrap_sub" => Ok(format!("(mod (+ (- {} {}) {}) {})", r, a, modulus, modulus)),
                "sat_add" => Ok(format!("(ite (> (+ {} {}) {}) {} (+ {} {}))", r, a, max_val, max_val, r, a)),
                "sat_sub" => Ok(format!("(ite (< (- {} {}) 0) 0 (- {} {}))", r, a, r, a)),
                "checked_add" => Ok(format!(
                    "(ite (< (+ {} {}) {}) (Opt__Int__Some (+ {} {})) Opt__Int__None)",
                    r, a, modulus, r, a
                )),
                "checked_sub" => Ok(format!(
                    "(ite (>= (- {} {}) 0) (Opt__Int__Some (- {} {})) Opt__Int__None)",
                    r, a, r, a
                )),
                other => Err(DirtError::new("SmtUnsupported", format!("SMT cannot translate method '{}'", other), None)),
            }
        }
        ExprKind::Call { callee, args } => {
            // Static capability call `Eff.method(args)` -> resolve via active_layers!
            if let Some((eff_part, method_name)) = callee.rsplit_once('.') {
                let eq = env.resolve_name(eff_part, ns);
                if let Some(layer_q) = active_layers.get(&eq) {
                    used_layers.insert(layer_q.clone());
                    let sym = smt_layer_method(layer_q, method_name);
                    if args.is_empty() {
                        return Ok(sym);
                    }
                    let mut parts = vec![sym];
                    for a in args {
                        parts.push(smt_expr(a, env, ns, None, var_types, active_layers, used_layers)?);
                    }
                    return Ok(format!("({})", parts.join(" ")));
                }
            }
            let q = env.resolve_name(callee, ns);
            // If calling an effectful fn under an active layer, inline its body with active_layers!
            if let Some(Decl::Fn { params, ret, body, effects, .. }) = env.fns.get(&q)
                && !effects.is_empty()
            {
                let f_ns = q.rsplit_once('.').map(|(p, _)| p);
                let mut f_vars = HashMap::new();
                let mut lets = Vec::new();
                for (p, a) in params.iter().zip(args.iter()) {
                    f_vars.insert(p.name.clone(), p.ty.clone());
                    let a_s = smt_expr(a, env, ns, Some(&p.ty), var_types, active_layers, used_layers)?;
                    lets.push(format!("({} {})", smt_var(&p.name), a_s));
                }
                let b_s = smt_expr(body, env, f_ns, Some(ret), &f_vars, active_layers, used_layers)?;
                return if lets.is_empty() {
                    Ok(b_s)
                } else {
                    Ok(format!("(let ({}) {})", lets.join(" "), b_s))
                };
            }
            let sym = smt_fn(&q);
            if args.is_empty() {
                return Ok(sym);
            }
            let mut parts = vec![sym];
            for a in args {
                parts.push(smt_expr(a, env, ns, None, var_types, active_layers, used_layers)?);
            }
            Ok(format!("({})", parts.join(" ")))
        }
        ExprKind::Ctor { ty, variant, fields } => {
            if ty == "Result" {
                let v = variant.as_deref().unwrap_or("");
                let (ok_t, err_t) = match expected {
                    Some(TypeExpr::Named { name, args }) if name == "Result" && args.len() == 2 => {
                        (smt_type(&args[0], env, ns)?, smt_type(&args[1], env, ns)?)
                    }
                    _ => return Err(DirtError::new("SmtUnsupported", "Result ctor requires expected Result<T, E> type", None)),
                };
                let val = smt_expr(&fields[0].1, env, ns, None, var_types, active_layers, used_layers)?;
                let ctor = format!("Res__{}__{}__{}", ok_t, err_t, v);
                return Ok(format!("({} {})", ctor, val));
            }
            if ty == "Option" {
                let v = variant.as_deref().unwrap_or("");
                let inner_t = match expected {
                    Some(TypeExpr::Named { name, args }) if name == "Option" && args.len() == 1 => {
                        smt_type(&args[0], env, ns)?
                    }
                    _ => "Int".to_string(),
                };
                if v == "None" {
                    return Ok(format!("Opt__{}__None", inner_t));
                }
                let val = smt_expr(&fields[0].1, env, ns, None, var_types, active_layers, used_layers)?;
                return Ok(format!("(Opt__{}__Some {})", inner_t, val));
            }

            let q = env.resolve_name(ty, ns);
            let q_id = smt_ident(&q);
            if let Some(vname) = variant {
                let ctor = smt_enum_ctor(&q, vname);
                let vdef = env
                    .enums
                    .get(&q)
                    .and_then(|vs| vs.iter().find(|v| &v.name == vname))
                    .ok_or_else(|| DirtError::new("UnknownVariant", format!("unknown {}::{}", ty, vname), None))?;
                if vdef.fields.is_empty() {
                    Ok(ctor)
                } else {
                    let mut parts = vec![ctor];
                    for (fname, fty) in &vdef.fields {
                        let (_, fexpr) = fields.iter().find(|(k, _)| k == fname).unwrap();
                        parts.push(smt_expr(fexpr, env, ns, Some(fty), var_types, active_layers, used_layers)?);
                    }
                    Ok(format!("({})", parts.join(" ")))
                }
            } else {
                let ctor = format!("mk__{}", q_id);
                let fdefs = env
                    .structs
                    .get(&q)
                    .or_else(|| env.errors.get(&q).map(|(_, f)| f))
                    .ok_or_else(|| DirtError::new("UnknownType", format!("unknown type '{}'", ty), None))?;
                if fdefs.is_empty() {
                    Ok(ctor)
                } else {
                    let mut parts = vec![ctor];
                    for (fname, fty) in fdefs {
                        let (_, fexpr) = fields.iter().find(|(k, _)| k == fname).unwrap();
                        parts.push(smt_expr(fexpr, env, ns, Some(fty), var_types, active_layers, used_layers)?);
                    }
                    Ok(format!("({})", parts.join(" ")))
                }
            }
        }
        ExprKind::FieldAccess { base, field } => {
            let b = smt_expr(base, env, ns, None, var_types, active_layers, used_layers)?;
            Ok(format!("(fld__{} {})", field, b))
        }
        ExprKind::Let { name, value, body, .. } => {
            let v = smt_expr(value, env, ns, None, var_types, active_layers, used_layers)?;
            let mut next_vars = var_types.clone();
            // P0 #3: Shadowing MUST overwrite or remove the old variable's type so outer U8 never leaks into `let x = 255;`!
            if let Some(vt) = infer_var_type(value, var_types, env, ns) {
                next_vars.insert(name.clone(), vt);
            } else if matches!(value.kind, ExprKind::LitU64(_)) {
                next_vars.insert(name.clone(), TypeExpr::Named { name: "U64".into(), args: vec![] });
            } else {
                next_vars.remove(name);
            }
            let b = smt_expr(body, env, ns, expected, &next_vars, active_layers, used_layers)?;
            Ok(format!("(let (({} {})) {})", smt_var(name), v, b))
        }
        ExprKind::Match { scrutinee, arms } => {
            let scr = smt_expr(scrutinee, env, ns, None, var_types, active_layers, used_layers)?;
            let mut acc: Option<String> = None;
            for arm in arms.iter().rev() {
                let mut next_vars = var_types.clone();
                if let Pattern::Ctor { ty, variant, fields } = &arm.pat {
                    let vname = variant.as_deref().unwrap_or("");
                    let q = env.resolve_name(ty, ns);
                    if let Some(variants) = env.enums.get(&q)
                        && let Some(vdef) = variants.iter().find(|v| v.name == vname)
                    {
                        for (fname, bind) in fields {
                            if let Some((_, fty)) = vdef.fields.iter().find(|(f, _)| f == fname)
                                && bind != "_"
                            {
                                next_vars.insert(bind.clone(), fty.clone());
                            }
                        }
                    }
                }
                let body_s = smt_expr(&arm.body, env, ns, expected, &next_vars, active_layers, used_layers)?;
                acc = match &arm.pat {
                    Pattern::Wildcard => Some(body_s),
                    Pattern::Var(v) => Some(format!("(let (({} {})) {})", smt_var(v), scr, body_s)),
                    Pattern::LitBool(b) => {
                        let cond = if *b { scr.clone() } else { format!("(not {})", scr) };
                        Some(match acc {
                            None => body_s,
                            Some(else_s) => format!("(ite {} {} {})", cond, body_s, else_s),
                        })
                    }
                    Pattern::LitU64(n) => {
                        let cond = format!("(= {} {})", scr, n);
                        Some(match acc {
                            None => body_s,
                            Some(else_s) => format!("(ite {} {} {})", cond, body_s, else_s),
                        })
                    }
                    Pattern::Ctor { ty, variant, fields } => {
                        let vname = variant.as_deref().unwrap_or("");
                        let (tester, bindings): (String, Vec<(String, String)>) = if ty == "Result" {
                            let res_prefix = infer_result_prefix(scrutinee, env, ns)?;
                            let t = format!("(is-{}__{} {})", res_prefix, vname, scr);
                            let mut bs = Vec::new();
                            if let Some((_, bind)) = fields.first() && bind != "_" {
                                let acc_fn = format!("{}__{}_val", res_prefix, vname);
                                bs.push((smt_var(bind), format!("({} {})", acc_fn, scr)));
                            }
                            (t, bs)
                        } else if ty == "Option" {
                            let opt_prefix = "Opt__Int";
                            let t = format!("(is-{}__{} {})", opt_prefix, vname, scr);
                            let mut bs = Vec::new();
                            if vname == "Some" && let Some((_, bind)) = fields.first() && bind != "_" {
                                bs.push((smt_var(bind), format!("({}__Some_val {})", opt_prefix, scr)));
                            }
                            (t, bs)
                        } else {
                            let q = env.resolve_name(ty, ns);
                            let ctor = smt_enum_ctor(&q, vname);
                            let t = format!("(is-{} {})", ctor, scr);
                            let mut bs = Vec::new();
                            for (fname, bind) in fields {
                                if bind != "_" {
                                    bs.push((smt_var(bind), format!("({}__{} {})", ctor, fname, scr)));
                                }
                            }
                            (t, bs)
                        };

                        let wrapped_body = if bindings.is_empty() {
                            body_s
                        } else {
                            let binds: Vec<String> = bindings.iter().map(|(k, v)| format!("({} {})", k, v)).collect();
                            format!("(let ({}) {})", binds.join(" "), body_s)
                        };
                        Some(match acc {
                            None => wrapped_body,
                            Some(else_s) => format!("(ite {} {} {})", tester, wrapped_body, else_s),
                        })
                    }
                };
            }
            acc.ok_or_else(|| DirtError::new("SmtUnsupported", "empty match", None))
        }
        ExprKind::Rewrite { body, .. } => {
            smt_expr(body, env, ns, expected, var_types, active_layers, used_layers)
        }
        _ => Err(DirtError::new("SmtUnsupported", "expression not supported in SMT backend", None)),
    }
}

fn infer_result_prefix(scrutinee: &Expr, env: &ModuleEnv, ns: Option<&str>) -> Result<String, DirtError> {
    if let ExprKind::Call { callee, .. } = &scrutinee.kind {
        let q = env.resolve_name(callee, ns);
        if let Some(Decl::Fn { ret: TypeExpr::Named { name, args }, .. }) = env.fns.get(&q)
            && name == "Result" && args.len() == 2
        {
            return Ok(format!(
                "Res__{}__{}",
                smt_type(&args[0], env, ns)?,
                smt_type(&args[1], env, ns)?
            ));
        }
    }
    Err(DirtError::new(
        "SmtUnsupported",
        "could not infer Result<T, E> type for match scrutinee in SMT",
        None,
    ))
}

fn build_smt_script(
    law_qual: &str,
    law_decl: &Decl,
    env: &ModuleEnv,
    override_fn: Option<(&str, &Decl)>,
) -> Result<(String, BTreeSet<String>), DirtError> {
    let ns = law_qual.rsplit_once('.').map(|(p, _)| p);
    let mut script = String::new();
    let mut used_layers = BTreeSet::new();
    script.push_str("(set-logic ALL)\n");

    let mut opts = HashSet::new();
    let mut ress = HashSet::new();
    for f in env.fns.values() {
        if let Decl::Fn { params, ret, .. } = f {
            for p in params {
                let _ = collect_used_res_opt(&p.ty, env, ns, &mut opts, &mut ress);
            }
            let _ = collect_used_res_opt(ret, env, ns, &mut opts, &mut ress);
        }
    }
    opts.insert("Int".to_string());

    let mut dt_sorts = Vec::new();
    let mut dt_defs = Vec::new();
    for (q, variants) in &env.enums {
        if env.generic_types.contains(q) {
            continue;
        }
        let id = smt_ident(q);
        dt_sorts.push(format!("({} 0)", id));
        let mut ctors = Vec::new();
        for v in variants {
            let ctor = smt_enum_ctor(q, &v.name);
            if v.fields.is_empty() {
                ctors.push(format!("({})", ctor));
            } else {
                let mut fs = Vec::new();
                for (fnm, fty) in &v.fields {
                    fs.push(format!("({}__{} {})", ctor, fnm, smt_type(fty, env, ns)?));
                }
                ctors.push(format!("({} {})", ctor, fs.join(" ")));
            }
        }
        dt_defs.push(format!("({})", ctors.join(" ")));
    }
    for (q, fields) in &env.structs {
        if env.generic_types.contains(q) {
            continue;
        }
        // Skip structs containing non-SMT collection fields (Array/Map/Bytes) when emitting SMT datatypes
        if fields.iter().any(|(_, fty)| type_has_non_smt(fty)) {
            continue;
        }
        let id = smt_ident(q);
        dt_sorts.push(format!("({} 0)", id));
        if fields.is_empty() {
            dt_defs.push(format!("((mk__{}))", id));
        } else {
            let mut fs = Vec::new();
            for (fnm, fty) in fields {
                fs.push(format!("(fld__{} {})", fnm, smt_type(fty, env, ns)?));
            }
            dt_defs.push(format!("((mk__{} {}))", id, fs.join(" ")));
        }
    }
    for (q, (_, fields)) in &env.errors {
        let id = smt_ident(q);
        dt_sorts.push(format!("({} 0)", id));
        if fields.is_empty() {
            dt_defs.push(format!("((mk__{}))", id));
        } else {
            let mut fs = Vec::new();
            for (fnm, fty) in fields {
                fs.push(format!("(err__{}__{} {})", id, fnm, smt_type(fty, env, ns)?));
            }
            dt_defs.push(format!("((mk__{} {}))", id, fs.join(" ")));
        }
    }
    for inner in &opts {
        let id = format!("Opt__{}", inner);
        dt_sorts.push(format!("({} 0)", id));
        dt_defs.push(format!("(({}__None) ({}__Some ({}__Some_val {})))", id, id, id, inner));
    }
    for (ok_t, err_t) in &ress {
        let id = format!("Res__{}__{}", ok_t, err_t);
        dt_sorts.push(format!("({} 0)", id));
        dt_defs.push(format!(
            "(({}__Ok ({}__Ok_val {})) ({}__Err ({}__Err_val {})))",
            id, id, ok_t, id, id, err_t
        ));
    }

    if !dt_sorts.is_empty() {
        script.push_str(&format!(
            "(declare-datatypes ({}) ({}))\n",
            dt_sorts.join(" "),
            dt_defs.join(" ")
        ));
    }

    // Emit pure layer methods for Z3 `provide { Layer }` verification!
    let empty_layers = HashMap::new();
    let mut scratch_layers = BTreeSet::new();
    for (lq, (_, methods)) in &env.layers {
        if env.extern_layers.contains(lq) {
            continue;
        }
        let l_ns = lq.rsplit_once('.').map(|(p, _)| p);
        for m in methods {
            let mut lvars = HashMap::new();
            let mut ps = Vec::new();
            for p in &m.params {
                lvars.insert(p.name.clone(), p.ty.clone());
                if let Ok(pt) = smt_type(&p.ty, env, l_ns) {
                    ps.push(format!("({} {})", smt_var(&p.name), pt));
                }
            }
            if ps.len() == m.params.len()
                && let Ok(ret_s) = smt_type(&m.ret, env, l_ns)
                && let Ok(body_s) = smt_expr(&m.body, env, l_ns, Some(&m.ret), &lvars, &empty_layers, &mut scratch_layers)
            {
                script.push_str(&format!(
                    "(define-fun {} ({}) {} {})\n",
                    smt_layer_method(lq, &m.name),
                    ps.join(" "),
                    ret_s,
                    body_s
                ));
            }
        }
    }

    let mut fns_map: BTreeMap<String, Decl> = env.fns.clone();
    if let Some((oq, od)) = override_fn {
        fns_map.insert(oq.to_string(), od.clone());
    }
    let mut reachable_fns: HashSet<String> = HashSet::new();
    let mut fn_worklist: Vec<String> = Vec::new();
    if let Decl::Law { lhs, rhs, .. } = law_decl {
        collect_expr_fn_calls(lhs, env, ns, &mut fn_worklist);
        collect_expr_fn_calls(rhs, env, ns, &mut fn_worklist);
    }
    while let Some(fq) = fn_worklist.pop() {
        if reachable_fns.insert(fq.clone())
            && let Some(Decl::Fn { body, .. }) = fns_map.get(&fq)
        {
            let f_ns = fq.rsplit_once('.').map(|(p, _)| p);
            collect_expr_fn_calls(body, env, f_ns, &mut fn_worklist);
        }
    }

    for (q, fdecl) in &fns_map {
        if !reachable_fns.contains(q) {
            continue;
        }
        if let Decl::Fn { params, ret, body, effects, .. } = fdecl {
            if !effects.is_empty() {
                continue;
            }
            let f_ns = q.rsplit_once('.').map(|(p, _)| p);
            let mut var_types = HashMap::new();
            let mut ps = Vec::new();
            for p in params {
                var_types.insert(p.name.clone(), p.ty.clone());
                if let Ok(pt) = smt_type(&p.ty, env, f_ns) {
                    ps.push(format!("({} {})", smt_var(&p.name), pt));
                } else {
                    ps.clear();
                    break;
                }
            }
            if ps.len() != params.len() {
                continue;
            }
            let Ok(ret_s) = smt_type(ret, env, f_ns) else { continue };
            let mut fn_layers = BTreeSet::new();
            let Ok(body_s) = smt_expr(body, env, f_ns, Some(ret), &var_types, &empty_layers, &mut fn_layers) else { continue };
            // P1 #6: Track if any pure function internally uses `provide` (it becomes model-dependent!)
            for l in fn_layers {
                used_layers.insert(l);
            }
            // Stage 3.1: Use `define-fun-rec` for recursive functions!
            let mut body_calls = Vec::new();
            collect_expr_fn_calls(body, env, f_ns, &mut body_calls);
            let kw = if body_calls.iter().any(|c| c == q) { "define-fun-rec" } else { "define-fun" };
            script.push_str(&format!(
                "({} {} ({}) {} {})\n",
                kw,
                smt_fn(q),
                ps.join(" "),
                ret_s,
                body_s
            ));
        }
    }

    if let Decl::Law { params, lhs, rhs, .. } = law_decl {
        let mut var_types = HashMap::new();
        for p in params {
            let pid = smt_var(&p.name);
            let pty = smt_type(&p.ty, env, ns)?;
            var_types.insert(p.name.clone(), p.ty.clone());
            script.push_str(&format!("(declare-const {} {})\n", pid, pty));
            if let Some(c) = smt_range_constraint(&pid, &p.ty) {
                script.push_str(&format!("(assert {})\n", c));
            }
        }
        let l = smt_expr(lhs, env, ns, None, &var_types, &empty_layers, &mut used_layers)?;
        let r = smt_expr(rhs, env, ns, None, &var_types, &empty_layers, &mut used_layers)?;
        let neg_eq = SExpr::list(vec![
            SExpr::atom("assert"),
            SExpr::call("not", vec![SExpr::call("=", vec![SExpr::atom(l), SExpr::atom(r)])]),
        ]);
        script.push_str(&format!("{}\n(check-sat)\n(get-model)\n", neg_eq.render()));
    }

    Ok((script, used_layers))
}

fn collect_expr_fn_calls(expr: &Expr, env: &ModuleEnv, ns: Option<&str>, out: &mut Vec<String>) {
    match &expr.kind {
        ExprKind::Call { callee, args } => {
            let q = env.resolve_name(callee, ns);
            if env.fns.contains_key(&q) {
                out.push(q);
            }
            for a in args {
                collect_expr_fn_calls(a, env, ns, out);
            }
        }
        ExprKind::BinOp { lhs, rhs, .. } => {
            collect_expr_fn_calls(lhs, env, ns, out);
            collect_expr_fn_calls(rhs, env, ns, out);
        }
        ExprKind::MethodCall { recv, args, .. } => {
            collect_expr_fn_calls(recv, env, ns, out);
            for a in args {
                collect_expr_fn_calls(a, env, ns, out);
            }
        }
        ExprKind::Ctor { fields, .. } => {
            for (_, e) in fields {
                collect_expr_fn_calls(e, env, ns, out);
            }
        }
        ExprKind::FieldAccess { base, .. } | ExprKind::Try(base) => collect_expr_fn_calls(base, env, ns, out),
        ExprKind::Let { value, body, .. } => {
            collect_expr_fn_calls(value, env, ns, out);
            collect_expr_fn_calls(body, env, ns, out);
        }
        ExprKind::Match { scrutinee, arms } => {
            collect_expr_fn_calls(scrutinee, env, ns, out);
            for a in arms {
                collect_expr_fn_calls(&a.body, env, ns, out);
            }
        }
        ExprKind::Provide { body, .. } => collect_expr_fn_calls(body, env, ns, out),
        ExprKind::Assert { cond, rest } => {
            collect_expr_fn_calls(cond, env, ns, out);
            collect_expr_fn_calls(rest, env, ns, out);
        }
        ExprKind::Rewrite { eq_proof, body } => {
            collect_expr_fn_calls(eq_proof, env, ns, out);
            collect_expr_fn_calls(body, env, ns, out);
        }
        _ => {}
    }
}

fn run_z3(script: &str, timeout_secs: u32) -> Result<ProofOutcome, DirtError> {
    let mut child = Command::new("z3")
        .arg("-in")
        .arg(format!("-T:{}", timeout_secs))
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        .spawn()
        .map_err(|e| DirtError::new("ToolMissing", format!("failed to spawn z3: {}", e), Some("install z3")))?;

    child
        .stdin
        .as_mut()
        .unwrap()
        .write_all(script.as_bytes())
        .map_err(|e| DirtError::new("IoFailed", e.to_string(), None))?;

    let out = child
        .wait_with_output()
        .map_err(|e| DirtError::new("IoFailed", e.to_string(), None))?;
    let stdout = String::from_utf8_lossy(&out.stdout);
    let first_line = stdout.lines().next().unwrap_or("").trim();

    match first_line {
        "unsat" => Ok(ProofOutcome::ProvedZ3),
        "sat" => {
            let model: String = stdout.lines().skip(1).take(12).collect::<Vec<_>>().join(" ");
            Ok(ProofOutcome::Falsified(model.trim().to_string()))
        }
        _ => Ok(ProofOutcome::Timeout),
    }
}

pub fn prove_law(law_qual: &str, law_decl: &Decl, env: &ModuleEnv) -> Result<ProofOutcome, DirtError> {
    let (script, used_layers) = build_smt_script(law_qual, law_decl, env, None)?;
    let outcome = run_z3(&script, 1)?;
    if outcome == ProofOutcome::ProvedZ3 && !used_layers.is_empty() {
        let joined = used_layers.into_iter().collect::<Vec<_>>().join(",");
        return Ok(ProofOutcome::ProvedUnder(joined));
    }
    if outcome == ProofOutcome::Timeout
        && let Some(Decl::Proof { body, .. }) = env.proofs.get(law_qual)
        && matches!(body.kind, ExprKind::Refl)
        && let Decl::Law { lhs, rhs, .. } = law_decl
        && lhs == rhs
    {
        return Ok(ProofOutcome::ProvedManual);
    }
    Ok(outcome)
}

pub fn run_mutation_gate(fn_qual: &str, env: &ModuleEnv) -> Result<MutationReport, DirtError> {
    let fdecl = env
        .fns
        .get(fn_qual)
        .ok_or_else(|| DirtError::new("NotFound", format!("fn '{}' not found", fn_qual), None))?;
    let mutants = generate_mutants(fdecl);
    let total_mutants = mutants.len();
    let mut killed = 0usize;
    let mut survived = Vec::new();

    for (label, mutant_decl) in mutants {
        let mut mutant_killed = false;
        for (lqual, ldecl) in &env.laws {
            if let Ok((script, _)) = build_smt_script(lqual, ldecl, env, Some((fn_qual, &mutant_decl)))
                && let Ok(ProofOutcome::Falsified(_)) = run_z3(&script, 1)
            {
                mutant_killed = true;
                break;
            }
        }
        if mutant_killed {
            killed += 1;
        } else {
            survived.push(label);
        }
    }

    Ok(MutationReport {
        total_mutants,
        killed,
        survived,
    })
}

fn generate_mutants(fdecl: &Decl) -> Vec<(String, Decl)> {
    let mut out = Vec::new();
    let Decl::Fn { name, export, type_params, budget, params, ret, effects, body } = fdecl else {
        return out;
    };

    if let ExprKind::Match { scrutinee, arms } = &body.kind && arms.len() >= 2 {
        for i in 0..arms.len() {
            for j in (i + 1)..arms.len() {
                if !pat_binds_vars(&arms[i].pat) && !pat_binds_vars(&arms[j].pat) && arms[i].body != arms[j].body {
                    let mut new_arms: Vec<MatchArm> = arms.clone();
                    let tmp = new_arms[i].body.clone();
                    new_arms[i].body = new_arms[j].body.clone();
                    new_arms[j].body = tmp;
                    out.push((
                        format!("swap_arms_{}_{}", i, j),
                        Decl::Fn {
                            name: name.clone(),
                            export: *export,
                            type_params: type_params.clone(),
                            budget: *budget,
                            params: params.clone(),
                            ret: ret.clone(),
                            effects: effects.clone(),
                            body: Expr {
                                node_id: body.node_id,
                                kind: ExprKind::Match {
                                    scrutinee: scrutinee.clone(),
                                    arms: new_arms,
                                },
                            },
                        },
                    ));
                }
            }
        }
    }
    out
}

fn pat_binds_vars(pat: &Pattern) -> bool {
    match pat {
        Pattern::Var(_) => true,
        Pattern::Ctor { fields, .. } => fields.iter().any(|(_, b)| b != "_"),
        _ => false,
    }
}
