use std::collections::{BTreeMap, HashMap, HashSet};

use crate::ast::{
    BinOp, Decl, Expr, ExprKind, MethodImpl, MethodSig, Pattern, Qty, TypeExpr, VariantDef, fmt_type,
    is_primitive_type,
};
use crate::validate::DirtError;

#[derive(Debug, Clone)]
pub struct HoleInfo {
    pub hole_name: String,
    pub expected_type: String,
    pub scope: Vec<(String, String)>,
}

#[derive(Debug, Clone)]
pub struct ModuleEnv {
    pub structs: BTreeMap<String, Vec<(String, TypeExpr)>>,
    pub secret_structs: HashSet<String>,
    pub generic_types: HashSet<String>,
    pub enums: BTreeMap<String, Vec<VariantDef>>,
    pub errors: BTreeMap<String, (String, Vec<(String, TypeExpr)>)>,
    pub effects: BTreeMap<String, Vec<MethodSig>>,
    pub layers: BTreeMap<String, (String, Vec<MethodImpl>)>,
    pub extern_layers: HashSet<String>,
    pub fns: BTreeMap<String, Decl>,
    pub laws: BTreeMap<String, Decl>,
    pub proofs: BTreeMap<String, Decl>,
    pub host_tests: BTreeMap<String, Decl>,
    pub short_to_qual: HashMap<String, String>,
    pub ambiguous_shorts: HashSet<String>,
}

impl ModuleEnv {
    pub fn from_decls(items: &[(String, String, Decl)]) -> Self {
        let mut env = Self {
            structs: BTreeMap::new(),
            secret_structs: HashSet::new(),
            generic_types: HashSet::new(),
            enums: BTreeMap::new(),
            errors: BTreeMap::new(),
            effects: BTreeMap::new(),
            layers: BTreeMap::new(),
            extern_layers: HashSet::new(),
            fns: BTreeMap::new(),
            laws: BTreeMap::new(),
            proofs: BTreeMap::new(),
            host_tests: BTreeMap::new(),
            short_to_qual: HashMap::new(),
            ambiguous_shorts: HashSet::new(),
        };
        for (qual, kind, decl) in items {
            let leaf = decl.leaf_name().to_string();
            if kind != "proof" {
                if let Some(existing) = env.short_to_qual.get(&leaf) {
                    if existing != qual {
                        env.ambiguous_shorts.insert(leaf.clone());
                    }
                } else {
                    env.short_to_qual.insert(leaf, qual.clone());
                }
            }
            match decl {
                Decl::Struct { secret, type_params, fields, .. } => {
                    env.structs.insert(qual.clone(), fields.clone());
                    if *secret {
                        env.secret_structs.insert(qual.clone());
                    }
                    if !type_params.is_empty() {
                        env.generic_types.insert(qual.clone());
                    }
                }
                Decl::Enum { type_params, variants, .. } => {
                    env.enums.insert(qual.clone(), variants.clone());
                    if !type_params.is_empty() {
                        env.generic_types.insert(qual.clone());
                    }
                }
                Decl::Error { root_kind, fields, .. } => {
                    env.errors.insert(qual.clone(), (root_kind.clone(), fields.clone()));
                }
                Decl::Effect { methods, .. } => {
                    env.effects.insert(qual.clone(), methods.clone());
                }
                Decl::Layer { effect, is_extern, methods, .. } => {
                    env.layers.insert(qual.clone(), (effect.clone(), methods.clone()));
                    if *is_extern {
                        env.extern_layers.insert(qual.clone());
                    }
                }
                Decl::Fn { .. } => {
                    env.fns.insert(qual.clone(), decl.clone());
                }
                Decl::Law { .. } => {
                    env.laws.insert(qual.clone(), decl.clone());
                }
                Decl::Proof { .. } => {
                    env.proofs.insert(qual.clone(), decl.clone());
                }
                Decl::HostTest { .. } => {
                    env.host_tests.insert(qual.clone(), decl.clone());
                }
            }
        }
        env
    }

    pub fn resolve_name(&self, name: &str, ns: Option<&str>) -> String {
        if self.structs.contains_key(name)
            || self.enums.contains_key(name)
            || self.errors.contains_key(name)
            || self.effects.contains_key(name)
            || self.layers.contains_key(name)
            || self.fns.contains_key(name)
        {
            return name.to_string();
        }
        if let Some(prefix) = ns {
            let candidate = format!("{}.{}", prefix, name);
            if self.structs.contains_key(&candidate)
                || self.enums.contains_key(&candidate)
                || self.errors.contains_key(&candidate)
                || self.effects.contains_key(&candidate)
                || self.layers.contains_key(&candidate)
                || self.fns.contains_key(&candidate)
            {
                return candidate;
            }
        }
        if !self.ambiguous_shorts.contains(name)
            && let Some(q) = self.short_to_qual.get(name)
        {
            return q.clone();
        }
        name.to_string()
    }

    pub fn is_error_type(&self, ty: &TypeExpr, ns: Option<&str>) -> bool {
        match ty {
            TypeExpr::Named { name, args } => {
                if !args.is_empty() {
                    return false;
                }
                let q = self.resolve_name(name, ns);
                self.errors.contains_key(&q)
            }
            TypeExpr::ErrorUnion(items) => !items.is_empty() && items.iter().all(|t| self.is_error_type(t, ns)),
        }
    }

    pub fn is_copy_type(&self, ty: &TypeExpr, ns: Option<&str>) -> bool {
        match ty {
            TypeExpr::Named { name, args } => match name.as_str() {
                "Bool" | "Unit" | "U8" | "U32" | "U64" | "I64" | "Nat" | "F64" => true,
                "Option" => args.first().is_some_and(|t| self.is_copy_type(t, ns)),
                "Result" => args.iter().all(|t| self.is_copy_type(t, ns)),
                "String" | "Bytes" | "Array" => false,
                _ => {
                    let q = self.resolve_name(name, ns);
                    if let Some(fields) = self.structs.get(&q) {
                        fields.iter().all(|(_, fty)| self.is_copy_type(fty, ns))
                    } else if let Some(variants) = self.enums.get(&q) {
                        variants
                            .iter()
                            .all(|v| v.fields.iter().all(|(_, fty)| self.is_copy_type(fty, ns)))
                    } else if let Some((_, fields)) = self.errors.get(&q) {
                        fields.iter().all(|(_, fty)| self.is_copy_type(fty, ns))
                    } else {
                        false
                    }
                }
            },
            TypeExpr::ErrorUnion(items) => items.iter().all(|t| self.is_copy_type(t, ns)),
        }
    }

    /// Detect mutual recursion cycles in the resolved fn call graph (Axiom A6).
    pub fn check_no_mutual_recursion(&self) -> Result<(), DirtError> {
        let mut edges: HashMap<String, Vec<String>> = HashMap::new();
        for (qual, decl) in &self.fns {
            if let Decl::Fn { body, .. } = decl {
                let ns = qual.rsplit_once('.').map(|(p, _)| p);
                let mut callees = Vec::new();
                collect_fn_callees(body, self, ns, &mut callees);
                // Exclude direct self-calls (checked by structural termination); keep cross-fn edges
                callees.retain(|c| c != qual);
                edges.insert(qual.clone(), callees);
            }
        }
        let mut color: HashMap<String, u8> = HashMap::new(); // 0=white, 1=gray, 2=black
        for start in self.fns.keys() {
            if color.get(start).copied().unwrap_or(0) == 0 {
                dfs_cycle(start, &edges, &mut color)?;
            }
        }
        Ok(())
    }
}

fn collect_fn_callees(expr: &Expr, env: &ModuleEnv, ns: Option<&str>, out: &mut Vec<String>) {
    match &expr.kind {
        ExprKind::Call { callee, args } => {
            out.push(env.resolve_name(callee, ns));
            for a in args {
                collect_fn_callees(a, env, ns, out);
            }
        }
        ExprKind::BinOp { lhs, rhs, .. } => {
            collect_fn_callees(lhs, env, ns, out);
            collect_fn_callees(rhs, env, ns, out);
        }
        ExprKind::MethodCall { recv, args, .. } => {
            collect_fn_callees(recv, env, ns, out);
            for a in args {
                collect_fn_callees(a, env, ns, out);
            }
        }
        ExprKind::Ctor { fields, .. } => {
            for (_, v) in fields {
                collect_fn_callees(v, env, ns, out);
            }
        }
        ExprKind::FieldAccess { base, .. } | ExprKind::Try(base) => collect_fn_callees(base, env, ns, out),
        ExprKind::Rewrite { eq_proof, body } => {
            collect_fn_callees(eq_proof, env, ns, out);
            collect_fn_callees(body, env, ns, out);
        }
        ExprKind::Let { value, body, .. } => {
            collect_fn_callees(value, env, ns, out);
            collect_fn_callees(body, env, ns, out);
        }
        ExprKind::Match { scrutinee, arms } => {
            collect_fn_callees(scrutinee, env, ns, out);
            for arm in arms {
                collect_fn_callees(&arm.body, env, ns, out);
            }
        }
        _ => {}
    }
}

fn dfs_cycle(
    node: &str,
    edges: &HashMap<String, Vec<String>>,
    color: &mut HashMap<String, u8>,
) -> Result<(), DirtError> {
    color.insert(node.to_string(), 1);
    if let Some(nexts) = edges.get(node) {
        for n in nexts {
            match color.get(n).copied().unwrap_or(0) {
                1 => {
                    return Err(DirtError::new(
                        "MutualRecursionForbidden",
                        format!("mutual recursion cycle involving '{}' -> '{}' (Axiom A6)", node, n),
                        Some("keep external function dependencies strictly acyclic"),
                    ));
                }
                0 => dfs_cycle(n, edges, color)?,
                _ => {}
            }
        }
    }
    color.insert(node.to_string(), 2);
    Ok(())
}

pub fn type_eq(a: &TypeExpr, b: &TypeExpr, env: &ModuleEnv, ns: Option<&str>) -> bool {
    match (a, b) {
        (TypeExpr::Named { name: na, args: aa }, TypeExpr::Named { name: nb, args: ab }) => {
            if aa.len() != ab.len() {
                return false;
            }
            let qa = if is_primitive_type(na) { na.clone() } else { env.resolve_name(na, ns) };
            let qb = if is_primitive_type(nb) { nb.clone() } else { env.resolve_name(nb, ns) };
            qa == qb && aa.iter().zip(ab.iter()).all(|(x, y)| type_eq(x, y, env, ns))
        }
        (TypeExpr::ErrorUnion(ia), TypeExpr::ErrorUnion(ib)) => {
            ia.len() == ib.len() && ia.iter().all(|x| ib.iter().any(|y| type_eq(x, y, env, ns)))
        }
        (TypeExpr::Named { .. }, TypeExpr::ErrorUnion(ib)) => ib.iter().any(|y| type_eq(a, y, env, ns)),
        _ => false,
    }
}

fn validate_type_expr(ty: &TypeExpr, env: &ModuleEnv, ns: Option<&str>, tparams: &HashSet<String>) -> Result<(), DirtError> {
    match ty {
        TypeExpr::Named { name, args } => {
            if tparams.contains(name) {
                return Ok(());
            }
            if matches!(name.as_str(), "Box" | "Array" | "Option") && args.len() != 1 {
                return Err(DirtError::new(
                    "TypeError",
                    format!("{} requires 1 type argument", name),
                    None,
                ));
            }
            if name == "Map" && args.len() != 2 {
                return Err(DirtError::new("TypeError", "Map requires 2 type arguments: Map<K, V>", None));
            }
            if name == "Result" {
                if args.len() != 2 {
                    return Err(DirtError::new("TypeError", "Result requires 2 type arguments: Result<T, E>", None));
                }
                validate_type_expr(&args[0], env, ns, tparams)?;
                validate_type_expr(&args[1], env, ns, tparams)?;
                if !env.is_error_type(&args[1], ns) {
                    return Err(DirtError::new(
                        "NonErrorInResult",
                        format!("Result error type '{}' must be a declared `error` type (not bare String/primitive)", fmt_type(&args[1])),
                        Some("declare `error MyErr : RootKind { ... }`"),
                    ));
                }
                return Ok(());
            }
            if !is_primitive_type(name) {
                let q = env.resolve_name(name, ns);
                if !env.structs.contains_key(&q) && !env.enums.contains_key(&q) && !env.errors.contains_key(&q) {
                    return Err(DirtError::new("UnknownType", format!("unknown type '{}'", name), None));
                }
            }
            for a in args {
                validate_type_expr(a, env, ns, tparams)?;
            }
            Ok(())
        }
        TypeExpr::ErrorUnion(items) => {
            for it in items {
                validate_type_expr(it, env, ns, tparams)?;
                if !env.is_error_type(it, ns) {
                    return Err(DirtError::new(
                        "NonErrorInResult",
                        format!("error union member '{}' must be a declared `error` type", fmt_type(it)),
                        None,
                    ));
                }
            }
            Ok(())
        }
    }
}

pub fn check_decl(qual: &str, decl: &Decl, env: &ModuleEnv) -> Result<Vec<HoleInfo>, DirtError> {
    let ns = qual.rsplit_once('.').map(|(p, _)| p);
    let mut holes = Vec::new();
    let empty_tp: HashSet<String> = HashSet::new();

    match decl {
        Decl::Struct { type_params, fields, .. } => {
            let tps: HashSet<String> = type_params.iter().cloned().collect();
            for (_, ty) in fields {
                validate_type_expr(ty, env, ns, &tps)?;
            }
        }
        Decl::Enum { type_params, variants, .. } => {
            let tps: HashSet<String> = type_params.iter().cloned().collect();
            let mut seen = HashSet::new();
            for v in variants {
                if !seen.insert(&v.name) {
                    return Err(DirtError::new("DuplicateVariant", format!("duplicate variant '{}'", v.name), None));
                }
                for (_, ty) in &v.fields {
                    validate_type_expr(ty, env, ns, &tps)?;
                }
            }
        }
        Decl::Error { fields, .. } => {
            for (_, ty) in fields {
                validate_type_expr(ty, env, ns, &empty_tp)?;
            }
        }
        Decl::Effect { methods, .. } => {
            for m in methods {
                for p in &m.params {
                    validate_type_expr(&p.ty, env, ns, &empty_tp)?;
                }
                validate_type_expr(&m.ret, env, ns, &empty_tp)?;
            }
        }
        Decl::Layer { name, effect, is_extern, methods } => {
            let eq = env.resolve_name(effect, ns);
            let sigs = env.effects.get(&eq).ok_or_else(|| {
                DirtError::new("UnknownEffect", format!("layer '{}' implements unknown effect '{}'", name, effect), None)
            })?;
            let mut seen_methods = HashSet::new();
            for imp in methods {
                if !seen_methods.insert(imp.name.as_str()) {
                    return Err(DirtError::new(
                        "DuplicateMethod",
                        format!("layer '{}' defines duplicate method '{}'", name, imp.name),
                        None,
                    ));
                }
                if !sigs.iter().any(|s| s.name == imp.name) {
                    return Err(DirtError::new(
                        "UnknownMethod",
                        format!("layer '{}' defines method '{}' not present in effect '{}'", name, imp.name, effect),
                        None,
                    ));
                }
            }
            let empty_effs: HashSet<String> = HashSet::new();
            for sig in sigs {
                let Some(imp) = methods.iter().find(|m| m.name == sig.name) else {
                    return Err(DirtError::new(
                        "MissingEffectMethod",
                        format!("layer '{}' missing method '{}' for effect '{}'", name, sig.name, effect),
                        None,
                    ));
                };
                if imp.params.len() != sig.params.len() {
                    return Err(DirtError::new(
                        "SignatureMismatch",
                        format!(
                            "layer '{}.{}' has {} params, effect '{}' expects {}",
                            name, imp.name, imp.params.len(), effect, sig.params.len()
                        ),
                        None,
                    ));
                }
                let mut scope: HashMap<String, (TypeExpr, Qty)> = HashMap::new();
                for (p, sp) in imp.params.iter().zip(sig.params.iter()) {
                    validate_type_expr(&p.ty, env, ns, &empty_tp)?;
                    if !type_eq(&p.ty, &sp.ty, env, ns) {
                        return Err(DirtError::new(
                            "SignatureMismatch",
                            format!(
                                "layer '{}.{}' param '{}' has type {}, effect expects {}",
                                name, imp.name, p.name, fmt_type(&p.ty), fmt_type(&sp.ty)
                            ),
                            None,
                        ));
                    }
                    scope.insert(p.name.clone(), (p.ty.clone(), p.qty));
                }
                validate_type_expr(&imp.ret, env, ns, &empty_tp)?;
                if !type_eq(&imp.ret, &sig.ret, env, ns) {
                    return Err(DirtError::new(
                        "SignatureMismatch",
                        format!(
                            "layer '{}.{}' returns {}, effect expects {}",
                            name, imp.name, fmt_type(&imp.ret), fmt_type(&sig.ret)
                        ),
                        None,
                    ));
                }
                if *is_extern {
                    // extern layer bodies are host-provided FFI; signatures validated above
                    continue;
                }
                let mut uses = HashMap::new();
                let mut subterms = HashSet::new();
                let got = check_expr(
                    &imp.body,
                    Some(&imp.ret),
                    Some(&imp.ret),
                    &scope,
                    &empty_effs,
                    env,
                    ns,
                    None,
                    None,
                    false,
                    &mut subterms,
                    &mut uses,
                    &mut holes,
                )?;
                if !type_eq(&got, &imp.ret, env, ns) {
                    return Err(DirtError::new(
                        "TypeMismatch",
                        format!("layer '{}.{}' expected {}, got {}", name, imp.name, fmt_type(&imp.ret), fmt_type(&got)),
                        None,
                    ));
                }
            }
        }
        Decl::HostTest { params, body, .. } => {
            let mut scope: HashMap<String, (TypeExpr, Qty)> = HashMap::new();
            for p in params {
                validate_type_expr(&p.ty, env, ns, &empty_tp)?;
                scope.insert(p.name.clone(), (p.ty.clone(), Qty::Reusable));
            }
            let empty_effs: HashSet<String> = HashSet::new();
            let mut uses = HashMap::new();
            let mut subterms = HashSet::new();
            let _ = check_expr(
                body,
                None,
                None,
                &scope,
                &empty_effs,
                env,
                ns,
                None,
                None,
                false,
                &mut subterms,
                &mut uses,
                &mut holes,
            )?;
        }
        Decl::Fn { name, type_params, params, ret, effects, body, .. } => {
            env.check_no_mutual_recursion()?;
            let tps: HashSet<String> = type_params.iter().cloned().collect();
            for p in params {
                validate_type_expr(&p.ty, env, ns, &tps)?;
            }
            validate_type_expr(ret, env, ns, &tps)?;
            let mut allowed_effs: HashSet<String> = HashSet::new();
            for eff in effects {
                let eq = env.resolve_name(eff, ns);
                if !env.effects.contains_key(&eq) {
                    return Err(DirtError::new(
                        "UnknownEffect",
                        format!("fn '{}' needs unknown effect '{}'", name, eff),
                        None,
                    ));
                }
                allowed_effs.insert(eq);
            }
            let mut scope: HashMap<String, (TypeExpr, Qty)> = HashMap::new();
            for p in params {
                scope.insert(p.name.clone(), (p.ty.clone(), p.qty));
            }
            let first_param = params.first().map(|p| p.name.as_str());
            let mut uses: HashMap<String, usize> = HashMap::new();
            let mut subterms: HashSet<String> = HashSet::new();
            let got = check_expr(
                body,
                Some(ret),
                Some(ret),
                &scope,
                &allowed_effs,
                env,
                ns,
                Some(qual),
                first_param,
                false,
                &mut subterms,
                &mut uses,
                &mut holes,
            )?;
            if !type_eq(&got, ret, env, ns) {
                return Err(DirtError::new(
                    "TypeMismatch",
                    format!("fn '{}' expected return {}, got {}", name, fmt_type(ret), fmt_type(&got)),
                    None,
                ));
            }
            for p in params {
                let count = uses.get(&p.name).copied().unwrap_or(0);
                if count > 1 && p.qty == Qty::Affine && !env.is_copy_type(&p.ty, ns) {
                    return Err(DirtError::new(
                        "AffineUseAfterMove",
                        format!("non-Copy parameter '{}' used {} times without '+'", p.name, count),
                        Some(&format!("mark parameter reusable: `+{}: {}`", p.name, fmt_type(&p.ty))),
                    ));
                }
            }
        }
        Decl::Law { name, params, lhs, rhs } => {
            for p in params {
                validate_type_expr(&p.ty, env, ns, &empty_tp)?;
            }
            let mut scope: HashMap<String, (TypeExpr, Qty)> = HashMap::new();
            for p in params {
                scope.insert(p.name.clone(), (p.ty.clone(), Qty::Reusable));
            }
            let empty_effs: HashSet<String> = HashSet::new();
            let mut uses = HashMap::new();
            let mut subterms = HashSet::new();
            let t_lhs = check_expr(lhs, None, None, &scope, &empty_effs, env, ns, None, None, true, &mut subterms, &mut uses, &mut holes)?;
            let t_rhs = check_expr(rhs, Some(&t_lhs), None, &scope, &empty_effs, env, ns, None, None, true, &mut subterms, &mut uses, &mut holes)?;
            if matches!(&t_lhs, TypeExpr::Named { name: t, .. } if t == "F64") {
                return Err(DirtError::new(
                    "FloatEqForbidden",
                    format!("law '{}' cannot use propositional == on F64", name),
                    Some("use F64.eq_bits"),
                ));
            }
            if !type_eq(&t_lhs, &t_rhs, env, ns) {
                return Err(DirtError::new(
                    "TypeMismatch",
                    format!("law '{}' lhs type {} != rhs type {}", name, fmt_type(&t_lhs), fmt_type(&t_rhs)),
                    None,
                ));
            }
            if !holes.is_empty() {
                return Err(DirtError::new(
                    "HoleInLaw",
                    format!("law '{}' cannot contain ?hole", name),
                    None,
                ));
            }
        }
        Decl::Proof { name, params, body } => {
            // P1 #7: Every proof MUST match an existing law with identical parameter types!
            let law_decl = env.laws.get(qual).ok_or_else(|| {
                DirtError::new(
                    "OrphanProof",
                    format!("proof '{}' has no matching law '{}'", name, qual),
                    Some("declare a matching `law` with the same name first"),
                )
            })?;
            let Decl::Law { params: law_params, lhs, rhs, .. } = law_decl else {
                unreachable!()
            };
            if params.len() != law_params.len()
                || !params
                    .iter()
                    .zip(law_params.iter())
                    .all(|(p, lp)| type_eq(&p.ty, &lp.ty, env, ns))
            {
                return Err(DirtError::new(
                    "ProofSignatureMismatch",
                    format!("proof '{}' parameters do not match law '{}'", name, qual),
                    None,
                ));
            }
            let mut scope: HashMap<String, (TypeExpr, Qty)> = HashMap::new();
            for p in params {
                scope.insert(p.name.clone(), (p.ty.clone(), Qty::Reusable));
            }
            let empty_effs: HashSet<String> = HashSet::new();
            let mut uses = HashMap::new();
            let mut subterms = HashSet::new();
            let _ = check_expr(body, None, None, &scope, &empty_effs, env, ns, None, None, true, &mut subterms, &mut uses, &mut holes)?;
            if !holes.is_empty() {
                return Err(DirtError::new(
                    "IncompleteProof",
                    format!("proof '{}' contains unresolved ?hole", name),
                    None,
                ));
            }
            if matches!(body.kind, ExprKind::Refl) {
                if lhs.kind != rhs.kind {
                    return Err(DirtError::new(
                        "InvalidProof",
                        format!("proof '{}' uses {{==}} but lhs and rhs are not definitionally equal", name),
                        None,
                    ));
                }
            } else {
                return Err(DirtError::new(
                    "InvalidProof",
                    format!("proof '{}' body is not a valid equality witness", name),
                    Some("use {==} for definitional equality or let Z3 prove the law"),
                ));
            }
        }
    }

    Ok(holes)
}

#[allow(clippy::too_many_arguments)]
fn check_expr(
    expr: &Expr,
    expected: Option<&TypeExpr>,
    enclosing_ret: Option<&TypeExpr>,
    scope: &HashMap<String, (TypeExpr, Qty)>,
    allowed_effects: &HashSet<String>,
    env: &ModuleEnv,
    ns: Option<&str>,
    self_fn_qual: Option<&str>,
    first_param: Option<&str>,
    in_spec: bool,
    subterms: &mut HashSet<String>,
    uses: &mut HashMap<String, usize>,
    holes: &mut Vec<HoleInfo>,
) -> Result<TypeExpr, DirtError> {
    match &expr.kind {
        ExprKind::Var(v) => {
            if let Some((ty, qty)) = scope.get(v) {
                // P1 #9: Erased parameters cannot escape into runtime fn bodies!
                if !in_spec && *qty == Qty::Erased {
                    return Err(DirtError::new(
                        "ErasedUseInRuntime",
                        format!("erased parameter '-{}' cannot be used in runtime code", v),
                        None,
                    ));
                }
                *uses.entry(v.clone()).or_insert(0) += 1;
                Ok(ty.clone())
            } else {
                Err(DirtError::new("UnknownVar", format!("undefined variable '{}'", v), None))
            }
        }
        ExprKind::SelfRef => Err(DirtError::new("InvalidSelfRef", "SelfRef must be called as a function", None)),
        ExprKind::LitBool(_) => Ok(TypeExpr::Named { name: "Bool".into(), args: vec![] }),
        ExprKind::LitU64(n) => {
            // P1 #8: Enforce literal range bounds for U8/U32/I64!
            if let Some(TypeExpr::Named { name, .. }) = expected {
                match name.as_str() {
                    "U8" => {
                        if *n > u8::MAX as u64 {
                            return Err(DirtError::new(
                                "LiteralOutOfRange",
                                format!("literal {} exceeds U8 range (0..=255)", n),
                                None,
                            ));
                        }
                        return Ok(TypeExpr::Named { name: "U8".into(), args: vec![] });
                    }
                    "U32" => {
                        if *n > u32::MAX as u64 {
                            return Err(DirtError::new(
                                "LiteralOutOfRange",
                                format!("literal {} exceeds U32 range (0..=4294967295)", n),
                                None,
                            ));
                        }
                        return Ok(TypeExpr::Named { name: "U32".into(), args: vec![] });
                    }
                    "I64" => {
                        if *n > i64::MAX as u64 {
                            return Err(DirtError::new(
                                "LiteralOutOfRange",
                                format!("literal {} exceeds I64 max", n),
                                None,
                            ));
                        }
                        return Ok(TypeExpr::Named { name: "I64".into(), args: vec![] });
                    }
                    "U64" | "Nat" => {
                        return Ok(TypeExpr::Named { name: name.clone(), args: vec![] });
                    }
                    _ => {}
                }
            }
            Ok(TypeExpr::Named { name: "U64".into(), args: vec![] })
        }
        ExprKind::LitI64(_) => Ok(TypeExpr::Named { name: "I64".into(), args: vec![] }),
        ExprKind::LitStr(_) => Ok(TypeExpr::Named { name: "String".into(), args: vec![] }),
        ExprKind::LitUnit => Ok(TypeExpr::Named { name: "Unit".into(), args: vec![] }),
        ExprKind::Refl => Ok(TypeExpr::Named { name: "Unit".into(), args: vec![] }),
        ExprKind::Hole(h) => {
            let exp = expected.map(fmt_type).unwrap_or_else(|| "?".to_string());
            let mut sc: Vec<(String, String)> = scope
                .iter()
                .map(|(k, (t, _))| (k.clone(), fmt_type(t)))
                .collect();
            sc.sort();
            holes.push(HoleInfo {
                hole_name: h.clone(),
                expected_type: exp,
                scope: sc,
            });
            Ok(expected.cloned().unwrap_or_else(|| TypeExpr::Named { name: "Unit".into(), args: vec![] }))
        }
        ExprKind::BinOp { op, lhs, rhs } => match op {
            BinOp::Add => {
                let tl = check_expr(lhs, expected, enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                let tr = check_expr(rhs, Some(&tl), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                if !matches!(&tl, TypeExpr::Named { name, .. } if name == "Nat") {
                    return Err(DirtError::new(
                        "ImplicitOverflowForbidden",
                        format!("operator '+' is only allowed on unbounded Nat, not {} (Axiom A4)", fmt_type(&tl)),
                        Some("use .checked_add(b), .wrap_add(b), or .sat_add(b) on fixed-width integers"),
                    ));
                }
                if !type_eq(&tl, &tr, env, ns) {
                    return Err(DirtError::new("TypeMismatch", "mismatched operands to '+'", None));
                }
                Ok(tl)
            }
            BinOp::And | BinOp::Or => {
                let bty = TypeExpr::Named { name: "Bool".into(), args: vec![] };
                let tl = check_expr(lhs, Some(&bty), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                let tr = check_expr(rhs, Some(&bty), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                if !type_eq(&tl, &bty, env, ns) || !type_eq(&tr, &bty, env, ns) {
                    return Err(DirtError::new("TypeMismatch", "boolean operator requires Bool operands", None));
                }
                Ok(bty)
            }
            BinOp::Eq | BinOp::Ne | BinOp::Lt | BinOp::Le | BinOp::Gt | BinOp::Ge => {
                let tl = check_expr(lhs, None, enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                let tr = check_expr(rhs, Some(&tl), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                if !type_eq(&tl, &tr, env, ns) {
                    return Err(DirtError::new(
                        "TypeMismatch",
                        format!("comparison operands differ: {} vs {}", fmt_type(&tl), fmt_type(&tr)),
                        None,
                    ));
                }
                Ok(TypeExpr::Named { name: "Bool".into(), args: vec![] })
            }
        },
        ExprKind::MethodCall { recv, method, args } => {
            let rty = check_expr(recv, None, enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
            let is_unsigned_int = matches!(&rty, TypeExpr::Named { name, .. } if matches!(name.as_str(), "U8" | "U32" | "U64"));
            let is_signed_int = matches!(&rty, TypeExpr::Named { name, .. } if name == "I64");
            match method.as_str() {
                "draw_u32" if matches!(&rty, TypeExpr::Named { name, .. } if name == "Tape") => {
                    Ok(TypeExpr::Named { name: "U32".into(), args: vec![] })
                }
                "pick" | "draw_u64" if matches!(&rty, TypeExpr::Named { name, .. } if name == "Tape") => {
                    Ok(TypeExpr::Named { name: "U64".into(), args: vec![] })
                }
                "draw_bool" if matches!(&rty, TypeExpr::Named { name, .. } if name == "Tape") => {
                    Ok(TypeExpr::Named { name: "Bool".into(), args: vec![] })
                }
                // Stage 1.2: Box<T>
                "unbox" if matches!(&rty, TypeExpr::Named { name, args } if name == "Box" && args.len() == 1) => {
                    if let TypeExpr::Named { args, .. } = rty { Ok(args[0].clone()) } else { unreachable!() }
                }
                // Stage 1.2: Array<T>
                "len" if matches!(&rty, TypeExpr::Named { name, .. } if matches!(name.as_str(), "Array" | "Map" | "Bytes" | "String")) => {
                    Ok(TypeExpr::Named { name: "U64".into(), args: vec![] })
                }
                "push" if matches!(&rty, TypeExpr::Named { name, args } if name == "Array" && args.len() == 1) => {
                    let elem_ty = match &rty { TypeExpr::Named { args, .. } => &args[0], _ => unreachable!() };
                    let aty = check_expr(&args[0], Some(elem_ty), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                    if !type_eq(&aty, elem_ty, env, ns) {
                        return Err(DirtError::new("TypeMismatch", "Array.push element type mismatch", None));
                    }
                    Ok(rty)
                }
                "get" if matches!(&rty, TypeExpr::Named { name, args } if name == "Array" && args.len() == 1) => {
                    let u64_ty = TypeExpr::Named { name: "U64".into(), args: vec![] };
                    let _ = check_expr(&args[0], Some(&u64_ty), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                    let elem_ty = match rty { TypeExpr::Named { mut args, .. } => args.remove(0), _ => unreachable!() };
                    Ok(TypeExpr::Named { name: "Option".into(), args: vec![elem_ty] })
                }
                // P0 #2: Enforce exact element/key/value types on get_u64 & get_str so integers NEVER become pointers!
                "get_u64" if matches!(&rty, TypeExpr::Named { name, args: targs } if (name == "Array" && targs.len() == 1) || (name == "Map" && targs.len() == 2)) => {
                    if args.len() != 1 {
                        return Err(DirtError::new("ArityError", "get_u64 takes 1 arg", None));
                    }
                    let u64_ty = TypeExpr::Named { name: "U64".into(), args: vec![] };
                    let str_ty = TypeExpr::Named { name: "String".into(), args: vec![] };
                    let (arg_ty, elem_ty) = match &rty {
                        TypeExpr::Named { name, args: targs } if name == "Map" => (&targs[0], &targs[1]),
                        TypeExpr::Named { args: targs, .. } => (&u64_ty, &targs[0]),
                        _ => unreachable!(),
                    };
                    if !type_eq(elem_ty, &u64_ty, env, ns) {
                        return Err(DirtError::new(
                            "TypeMismatch",
                            format!("get_u64 requires U64 element/value type, got {}", fmt_type(elem_ty)),
                            None,
                        ));
                    }
                    if matches!(&rty, TypeExpr::Named { name, .. } if name == "Map") && !type_eq(arg_ty, &str_ty, env, ns) {
                        return Err(DirtError::new("TypeMismatch", "Map.get_u64 requires String key", None));
                    }
                    let got_arg = check_expr(&args[0], Some(arg_ty), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                    if !type_eq(&got_arg, arg_ty, env, ns) {
                        return Err(DirtError::new("TypeMismatch", "get_u64 index/key type mismatch", None));
                    }
                    Ok(u64_ty)
                }
                "get_str" if matches!(&rty, TypeExpr::Named { name, args: targs } if (name == "Array" && targs.len() == 1) || (name == "Map" && targs.len() == 2)) => {
                    if args.len() != 1 {
                        return Err(DirtError::new("ArityError", "get_str takes 1 arg", None));
                    }
                    let u64_ty = TypeExpr::Named { name: "U64".into(), args: vec![] };
                    let str_ty = TypeExpr::Named { name: "String".into(), args: vec![] };
                    let (arg_ty, elem_ty) = match &rty {
                        TypeExpr::Named { name, args: targs } if name == "Map" => (&targs[0], &targs[1]),
                        TypeExpr::Named { args: targs, .. } => (&u64_ty, &targs[0]),
                        _ => unreachable!(),
                    };
                    if !type_eq(elem_ty, &str_ty, env, ns) {
                        return Err(DirtError::new(
                            "TypeMismatch",
                            format!("get_str requires String element/value type, got {}", fmt_type(elem_ty)),
                            None,
                        ));
                    }
                    if matches!(&rty, TypeExpr::Named { name, .. } if name == "Map") && !type_eq(arg_ty, &str_ty, env, ns) {
                        return Err(DirtError::new("TypeMismatch", "Map.get_str requires String key", None));
                    }
                    let got_arg = check_expr(&args[0], Some(arg_ty), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                    if !type_eq(&got_arg, arg_ty, env, ns) {
                        return Err(DirtError::new("TypeMismatch", "get_str index/key type mismatch", None));
                    }
                    Ok(str_ty)
                }
                "byte_at" if matches!(&rty, TypeExpr::Named { name, .. } if name == "String") => {
                    let u64_ty = TypeExpr::Named { name: "U64".into(), args: vec![] };
                    let _ = check_expr(&args[0], Some(&u64_ty), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                    Ok(u64_ty)
                }
                "escape_c" if matches!(&rty, TypeExpr::Named { name, .. } if name == "String") => {
                    Ok(TypeExpr::Named { name: "String".into(), args: vec![] })
                }
                "to_str" if is_unsigned_int => {
                    Ok(TypeExpr::Named { name: "String".into(), args: vec![] })
                }
                "set" if matches!(&rty, TypeExpr::Named { name, args } if name == "Array" && args.len() == 1) => {
                    if args.len() != 2 {
                        return Err(DirtError::new("ArityError", "Array.set takes 2 args (index, value)", None));
                    }
                    let u64_ty = TypeExpr::Named { name: "U64".into(), args: vec![] };
                    let ity = check_expr(&args[0], Some(&u64_ty), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                    if !type_eq(&ity, &u64_ty, env, ns) {
                        return Err(DirtError::new("TypeMismatch", "Array.set index must be U64", None));
                    }
                    let elem_ty = match &rty { TypeExpr::Named { args, .. } => &args[0], _ => unreachable!() };
                    let vty = check_expr(&args[1], Some(elem_ty), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                    if !type_eq(&vty, elem_ty, env, ns) {
                        return Err(DirtError::new("TypeMismatch", "Array.set value type mismatch", None));
                    }
                    Ok(rty)
                }
                // Stage 1.2: Map<K, V>
                "insert" if matches!(&rty, TypeExpr::Named { name, args } if name == "Map" && args.len() == 2) => {
                    if args.len() != 2 {
                        return Err(DirtError::new("ArityError", "Map.insert takes 2 args (key, value)", None));
                    }
                    let (kty, vty) = match &rty { TypeExpr::Named { args, .. } => (&args[0], &args[1]), _ => unreachable!() };
                    let ak = check_expr(&args[0], Some(kty), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                    let av = check_expr(&args[1], Some(vty), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                    if !type_eq(&ak, kty, env, ns) || !type_eq(&av, vty, env, ns) {
                        return Err(DirtError::new("TypeMismatch", "Map.insert key or value type mismatch", None));
                    }
                    Ok(rty)
                }
                "get" if matches!(&rty, TypeExpr::Named { name, args } if name == "Map" && args.len() == 2) => {
                    let (kty, vty) = match rty { TypeExpr::Named { mut args, .. } => { let v = args.remove(1); let k = args.remove(0); (k, v) }, _ => unreachable!() };
                    let _ = check_expr(&args[0], Some(&kty), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                    Ok(TypeExpr::Named { name: "Option".into(), args: vec![vty] })
                }
                "contains" if matches!(&rty, TypeExpr::Named { name, args } if name == "Map" && args.len() == 2) => {
                    let kty = match &rty { TypeExpr::Named { args, .. } => &args[0], _ => unreachable!() };
                    let _ = check_expr(&args[0], Some(kty), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                    Ok(TypeExpr::Named { name: "Bool".into(), args: vec![] })
                }
                // Stage 1.2: String & Bytes ops
                "concat" if matches!(&rty, TypeExpr::Named { name, .. } if name == "String" || name == "Bytes") => {
                    let _ = check_expr(&args[0], Some(&rty), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                    Ok(rty)
                }
                "slice" if matches!(&rty, TypeExpr::Named { name, .. } if name == "String") => {
                    let u64_ty = TypeExpr::Named { name: "U64".into(), args: vec![] };
                    let _ = check_expr(&args[0], Some(&u64_ty), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                    let _ = check_expr(&args[1], Some(&u64_ty), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                    Ok(rty)
                }
                "contains" | "starts_with" if matches!(&rty, TypeExpr::Named { name, .. } if name == "String") => {
                    let aty = check_expr(&args[0], Some(&rty), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                    if !type_eq(&aty, &rty, env, ns) {
                        return Err(DirtError::new("TypeMismatch", format!("String.{} requires String arg", method), None));
                    }
                    Ok(TypeExpr::Named { name: "Bool".into(), args: vec![] })
                }
                "strip_quoted" if matches!(&rty, TypeExpr::Named { name, .. } if name == "String") => {
                    Ok(TypeExpr::Named { name: "String".into(), args: vec![] })
                }
                "is_uint" if matches!(&rty, TypeExpr::Named { name, .. } if name == "String") => {
                    Ok(TypeExpr::Named { name: "Bool".into(), args: vec![] })
                }
                "extract_between" if matches!(&rty, TypeExpr::Named { name, .. } if name == "String") => {
                    let sty = TypeExpr::Named { name: "String".into(), args: vec![] };
                    let a0 = check_expr(&args[0], Some(&sty), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                    let a1 = check_expr(&args[1], Some(&sty), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                    if !type_eq(&a0, &sty, env, ns) || !type_eq(&a1, &sty, env, ns) {
                        return Err(DirtError::new("TypeMismatch", "String.extract_between requires (String, String)", None));
                    }
                    Ok(sty)
                }
                "char_at" if matches!(&rty, TypeExpr::Named { name, .. } if name == "String") => {
                    let u64_ty = TypeExpr::Named { name: "U64".into(), args: vec![] };
                    let _ = check_expr(&args[0], Some(&u64_ty), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                    Ok(TypeExpr::Named { name: "Option".into(), args: vec![TypeExpr::Named { name: "String".into(), args: vec![] }] })
                }
                "to_bytes" if matches!(&rty, TypeExpr::Named { name, .. } if name == "String") => {
                    Ok(TypeExpr::Named { name: "Bytes".into(), args: vec![] })
                }
                "get" if matches!(&rty, TypeExpr::Named { name, .. } if name == "Bytes") => {
                    let u64_ty = TypeExpr::Named { name: "U64".into(), args: vec![] };
                    let _ = check_expr(&args[0], Some(&u64_ty), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                    Ok(TypeExpr::Named { name: "Option".into(), args: vec![TypeExpr::Named { name: "U8".into(), args: vec![] }] })
                }
                "checked_add" | "checked_sub" | "checked_mul" | "checked_div" | "checked_rem" => {
                    if !is_unsigned_int && !is_signed_int {
                        return Err(DirtError::new("TypeError", format!("{} requires integer receiver", method), None));
                    }
                    if args.len() != 1 {
                        return Err(DirtError::new("ArityError", format!("{} takes 1 arg", method), None));
                    }
                    let aty = check_expr(&args[0], Some(&rty), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                    if !type_eq(&rty, &aty, env, ns) {
                        return Err(DirtError::new("TypeMismatch", "checked arithmetic operand mismatch", None));
                    }
                    Ok(TypeExpr::Named { name: "Option".into(), args: vec![rty] })
                }
                "wrap_add" | "wrap_sub" | "wrap_mul" | "sat_add" | "sat_sub" | "sat_mul"
                | "bit_and" | "bit_or" | "bit_xor" | "shl" | "shr" => {
                    if !is_unsigned_int && !is_signed_int {
                        return Err(DirtError::new("TypeError", format!("{} requires integer receiver", method), None));
                    }
                    if args.len() != 1 {
                        return Err(DirtError::new("ArityError", format!("{} takes 1 arg", method), None));
                    }
                    let aty = check_expr(&args[0], Some(&rty), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                    if !type_eq(&rty, &aty, env, ns) {
                        return Err(DirtError::new("TypeMismatch", "arithmetic operand mismatch", None));
                    }
                    Ok(rty)
                }
                other => Err(DirtError::new("UnknownMethod", format!("unknown method '{}'", other), None)),
            }
        }
        ExprKind::Call { callee, args } => {
            // Support effect operation call `Eff.method(args)` with P0 #2 capability gate!
            if let Some((eff_part, method_name)) = callee.rsplit_once('.') {
                let eq = env.resolve_name(eff_part, ns);
                if let Some(sigs) = env.effects.get(&eq) {
                    if !allowed_effects.contains(&eq) {
                        return Err(DirtError::new(
                            "MissingCapability",
                            format!("effect '{}' is not in scope when calling '{}'", eq, callee),
                            Some(&format!("add `needs {{ {} }}` or wrap in `provide {{ <Layer> }}`", eff_part)),
                        ));
                    }
                    let sig = sigs.iter().find(|m| m.name == method_name).ok_or_else(|| {
                        DirtError::new("UnknownMethod", format!("effect '{}' has no method '{}'", eff_part, method_name), None)
                    })?;
                    if sig.params.len() != args.len() {
                        return Err(DirtError::new("ArityError", format!("{} expects {} args", callee, sig.params.len()), None));
                    }
                    for (p, a) in sig.params.iter().zip(args.iter()) {
                        let aty = check_expr(a, Some(&p.ty), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                        if !type_eq(&aty, &p.ty, env, ns) {
                            return Err(DirtError::new("TypeMismatch", format!("arg '{}' mismatch in '{}'", p.name, callee), None));
                        }
                    }
                    return Ok(sig.ret.clone());
                }
            }

            let q = env.resolve_name(callee, ns);
            // P1 #9: Check self-recursion against RESOLVED qualified name!
            if let Some(sf_qual) = self_fn_qual && q == sf_qual {
                // P0 #1: ONLY `sat_sub(k >= 1)` is well-founded under `fp > 0` (NEVER `wrap_sub(2)` which cycles on odd n!)
                let first_arg_is_subterm = args.first().is_some_and(|a| match &a.kind {
                    ExprKind::Var(v) => subterms.contains(v),
                    ExprKind::MethodCall { recv, method, args: margs }
                        if method == "sat_sub"
                            && matches!(margs.first().map(|e| &e.kind), Some(ExprKind::LitU64(k)) if *k >= 1) =>
                    {
                        matches!(&recv.kind, ExprKind::Var(fp) if subterms.contains(&format!("$pos:{}", fp)))
                    }
                    _ => false,
                });
                if !first_arg_is_subterm {
                    return Err(DirtError::new(
                        "NonTerminatingRecursion",
                        format!("recursive call to '{}' must pass a structurally smaller subterm of its first parameter", sf_qual),
                        Some("destruct the first parameter in a `match` or guard `rem > 0` and recurse on `rem.sat_sub(1)`"),
                    ));
                }
            }
            let fdecl = env.fns.get(&q).ok_or_else(|| {
                DirtError::new("UnknownFn", format!("undefined function '{}'", callee), None)
            })?;
            // P0 #2: Enforce transitive purity — laws/proofs cannot call fns that transitively use extern layers!
            if in_spec && fn_uses_extern_layer_transitive(&q, env, &mut HashSet::new()) {
                return Err(DirtError::new(
                    "ExternLayerInPure",
                    format!("cannot call '{}' in law/proof because it transitively provides an extern layer", callee),
                    None,
                ));
            }
            if let Decl::Fn { params, ret, effects: callee_effects, .. } = fdecl {
                // P0 #2: Callee capability row must be a subset of caller's allowed_effects!
                let callee_ns = q.rsplit_once('.').map(|(p, _)| p);
                for ce in callee_effects {
                    let ce_q = env.resolve_name(ce, callee_ns);
                    if !allowed_effects.contains(&ce_q) {
                        return Err(DirtError::new(
                            "MissingCapability",
                            format!("calling '{}' requires effect '{}'", callee, ce_q),
                            Some(&format!("add `needs {{ {} }}` or wrap in `provide {{ <Layer> }}`", ce)),
                        ));
                    }
                }
                if params.len() != args.len() {
                    return Err(DirtError::new(
                        "ArityError",
                        format!("fn '{}' expects {} args, got {}", callee, params.len(), args.len()),
                        None,
                    ));
                }
                for (p, a) in params.iter().zip(args.iter()) {
                    let aty = check_expr(a, Some(&p.ty), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                    if !type_eq(&aty, &p.ty, env, ns) {
                        return Err(DirtError::new(
                            "TypeMismatch",
                            format!("arg '{}' to '{}' expected {}, got {}", p.name, callee, fmt_type(&p.ty), fmt_type(&aty)),
                            None,
                        ));
                    }
                }
                Ok(ret.clone())
            } else {
                Err(DirtError::new("TypeError", format!("'{}' is not a function", callee), None))
            }
        }
        ExprKind::Ctor { ty, variant, fields } => {
            if ty == "Result" {
                let v = variant.as_deref().unwrap_or("");
                if v == "Ok" && fields.len() == 1 {
                    let exp_ok = match expected {
                        Some(TypeExpr::Named { name, args }) if name == "Result" && args.len() == 2 => Some(&args[0]),
                        _ => None,
                    };
                    let ok_ty = check_expr(&fields[0].1, exp_ok, enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                    let err_ty = match expected {
                        Some(TypeExpr::Named { name, args }) if name == "Result" && args.len() == 2 => args[1].clone(),
                        _ => TypeExpr::Named { name: "Unit".into(), args: vec![] },
                    };
                    return Ok(TypeExpr::Named { name: "Result".into(), args: vec![ok_ty, err_ty] });
                }
                if v == "Err" && fields.len() == 1 {
                    let exp_err = match expected {
                        Some(TypeExpr::Named { name, args }) if name == "Result" && args.len() == 2 => Some(&args[1]),
                        _ => None,
                    };
                    let err_ty = check_expr(&fields[0].1, exp_err, enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                    if !env.is_error_type(&err_ty, ns) {
                        return Err(DirtError::new(
                            "NonErrorInResult",
                            format!("Result::Err value must be a declared `error` type, got {}", fmt_type(&err_ty)),
                            None,
                        ));
                    }
                    let ok_ty = match expected {
                        Some(TypeExpr::Named { name, args }) if name == "Result" && args.len() == 2 => args[0].clone(),
                        _ => TypeExpr::Named { name: "Unit".into(), args: vec![] },
                    };
                    return Ok(TypeExpr::Named { name: "Result".into(), args: vec![ok_ty, err_ty] });
                }
                return Err(DirtError::new("UnknownVariant", format!("invalid Result::{}", v), None));
            }
            if ty == "Box" && variant.as_deref() == Some("new") && fields.len() == 1 {
                let inner = check_expr(&fields[0].1, None, enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                return Ok(TypeExpr::Named { name: "Box".into(), args: vec![inner] });
            }
            if ty == "Array" && variant.as_deref() == Some("new") && fields.is_empty() {
                if let Some(TypeExpr::Named { name, args }) = expected
                    && name == "Array" && args.len() == 1
                {
                    return Ok(TypeExpr::Named { name: "Array".into(), args: args.clone() });
                }
                return Ok(TypeExpr::Named {
                    name: "Array".into(),
                    args: vec![TypeExpr::Named { name: "U64".into(), args: vec![] }],
                });
            }
            if ty == "Map" && variant.as_deref() == Some("new") && fields.is_empty() {
                if let Some(TypeExpr::Named { name, args }) = expected
                    && name == "Map" && args.len() == 2
                {
                    return Ok(TypeExpr::Named { name: "Map".into(), args: args.clone() });
                }
                return Ok(TypeExpr::Named {
                    name: "Map".into(),
                    args: vec![
                        TypeExpr::Named { name: "String".into(), args: vec![] },
                        TypeExpr::Named { name: "U64".into(), args: vec![] },
                    ],
                });
            }
            if ty == "Bytes" && variant.as_deref() == Some("from_str") && fields.len() == 1 {
                let sty = TypeExpr::Named { name: "String".into(), args: vec![] };
                let _ = check_expr(&fields[0].1, Some(&sty), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                return Ok(TypeExpr::Named { name: "Bytes".into(), args: vec![] });
            }
            if ty == "Option" {
                let v = variant.as_deref().unwrap_or("");
                if v == "Some" && fields.len() == 1 {
                    let exp_inner = match expected {
                        Some(TypeExpr::Named { name, args }) if name == "Option" && args.len() == 1 => Some(&args[0]),
                        _ => None,
                    };
                    let inner = check_expr(&fields[0].1, exp_inner, enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                    return Ok(TypeExpr::Named { name: "Option".into(), args: vec![inner] });
                }
                if v == "None" && fields.is_empty() {
                    // P1 #8: Option::None ONLY matches Option<T>, never Bool/U64!
                    if let Some(TypeExpr::Named { name, args }) = expected
                        && name == "Option" && args.len() == 1
                    {
                        return Ok(TypeExpr::Named { name: "Option".into(), args: args.clone() });
                    }
                    return Err(DirtError::new(
                        "TypeMismatch",
                        format!(
                            "Option::None cannot satisfy expected type {}",
                            expected.map(fmt_type).unwrap_or_else(|| "unknown".into())
                        ),
                        None,
                    ));
                }
                return Err(DirtError::new("UnknownVariant", format!("invalid Option::{}", v), None));
            }

            let q = env.resolve_name(ty, ns);
            if let Some(vname) = variant {
                let variants = env.enums.get(&q).ok_or_else(|| {
                    DirtError::new("UnknownType", format!("unknown enum '{}'", ty), None)
                })?;
                let vdef = variants.iter().find(|v| &v.name == vname).ok_or_else(|| {
                    DirtError::new("UnknownVariant", format!("enum '{}' has no variant '{}'", ty, vname), None)
                })?;
                check_ctor_fields(vname, &vdef.fields, fields, enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                Ok(TypeExpr::Named { name: q, args: vec![] })
            } else if let Some(sfields) = env.structs.get(&q) {
                check_ctor_fields(ty, sfields, fields, enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                Ok(TypeExpr::Named { name: q, args: vec![] })
            } else if let Some((_, efields)) = env.errors.get(&q) {
                check_ctor_fields(ty, efields, fields, enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
                Ok(TypeExpr::Named { name: q, args: vec![] })
            } else {
                Err(DirtError::new("UnknownType", format!("unknown constructor type '{}'", ty), None))
            }
        }
        ExprKind::FieldAccess { base, field } => {
            let bty = check_expr(base, None, enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
            if let TypeExpr::Named { name, .. } = bty {
                let q = env.resolve_name(&name, ns);
                if let Some(sfields) = env.structs.get(&q)
                    && let Some((_, fty)) = sfields.iter().find(|(f, _)| f == field)
                {
                    return Ok(fty.clone());
                }
                if let Some((_, efields)) = env.errors.get(&q)
                    && let Some((_, fty)) = efields.iter().find(|(f, _)| f == field)
                {
                    return Ok(fty.clone());
                }
            }
            Err(DirtError::new("UnknownField", format!("unknown field '.{}'", field), None))
        }
        ExprKind::Let { name, reusable, value, body } => {
            let vty = check_expr(value, None, enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
            if name.starts_with('_') && matches!(&vty, TypeExpr::Named { name: t, .. } if t == "Result") {
                return Err(DirtError::new(
                    "DroppedResult",
                    "cannot silently discard a Result with '_' (Axiom A4)",
                    Some("handle the Result in a `match` or propagate it with `?`"),
                ));
            }
            let mut next_scope = scope.clone();
            let qty = if *reusable { Qty::Reusable } else { Qty::Affine };
            next_scope.insert(name.clone(), (vty.clone(), qty));
            // P0 #1: Shadowing `name` MUST invalidate stale subterm and `$pos:<name>` facts!
            let mut next_subterms = subterms.clone();
            next_subterms.remove(name);
            next_subterms.remove(&format!("$pos:{}", name));
            if let ExprKind::MethodCall { recv, method, args: margs } = &value.kind
                && method == "sat_sub"
                && matches!(margs.first().map(|e| &e.kind), Some(ExprKind::LitU64(k)) if *k >= 1)
                && matches!(&recv.kind, ExprKind::Var(fp) if subterms.contains(&format!("$pos:{}", fp)))
            {
                next_subterms.insert(name.clone());
            }
            let mut local_uses = uses.clone();
            let res = check_expr(body, expected, enclosing_ret, &next_scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, &mut next_subterms, &mut local_uses, holes)?;
            let delta = local_uses.get(name).copied().unwrap_or(0) - uses.get(name).copied().unwrap_or(0);
            if !in_spec && !*reusable && delta > 1 && !env.is_copy_type(&vty, ns) {
                return Err(DirtError::new(
                    "AffineUseAfterMove",
                    format!("non-Copy let binding '{}' used {} times", name, delta),
                    Some(&format!("mark reusable: `let +{} = ...;`", name)),
                ));
            }
            *uses = local_uses;
            Ok(res)
        }
        ExprKind::Match { scrutinee, arms } => {
            let sty = check_expr(scrutinee, None, enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
            let scrut_is_first = first_param.is_some_and(|fp| matches!(&scrutinee.kind, ExprKind::Var(v) if v == fp));
            if arms.is_empty() {
                return Err(DirtError::new("NonExhaustiveMatch", "match must have at least one arm", None));
            }

            let mut covered_variants: HashSet<String> = HashSet::new();
            let mut has_wildcard = false;
            let mut result_ty: Option<TypeExpr> = expected.cloned();

            for arm in arms {
                let mut next_scope = scope.clone();
                let mut next_subterms = subterms.clone();
                // P0 #4: Validate every pattern against the scrutinee type!
                match &arm.pat {
                    Pattern::Wildcard => has_wildcard = true,
                    Pattern::Var(v) => {
                        has_wildcard = true;
                        next_scope.insert(v.clone(), (sty.clone(), Qty::Affine));
                    }
                    Pattern::LitBool(b) => {
                        if !matches!(&sty, TypeExpr::Named { name, .. } if name == "Bool") {
                            return Err(DirtError::new(
                                "PatternTypeMismatch",
                                format!("Bool pattern cannot match scrutinee of type {}", fmt_type(&sty)),
                                None,
                            ));
                        }
                        // Well-founded U64 termination: ONLY for unsigned first_param!
                        if let Some(fp) = first_param
                            && matches!(scope.get(fp).map(|(t, _)| t), Some(TypeExpr::Named { name: tn, .. }) if matches!(tn.as_str(), "U8" | "U32" | "U64"))
                            && expr_guarantees_pos(scrutinee, fp, *b)
                        {
                            next_subterms.insert(format!("$pos:{}", fp));
                        }
                        covered_variants.insert(if *b { "true".into() } else { "false".into() });
                    }
                    Pattern::LitU64(n) => {
                        let ok_int = matches!(&sty, TypeExpr::Named { name, .. } if matches!(name.as_str(), "U8" | "U32" | "U64" | "I64" | "Nat"));
                        if !ok_int {
                            return Err(DirtError::new(
                                "PatternTypeMismatch",
                                format!("integer pattern '{}' cannot match scrutinee of type {}", n, fmt_type(&sty)),
                                None,
                            ));
                        }
                        covered_variants.insert(n.to_string());
                    }
                    Pattern::Ctor { ty, variant, fields } => {
                        let vname = variant.as_deref().unwrap_or("");
                        covered_variants.insert(vname.to_string());
                        if ty == "Result" {
                            if let TypeExpr::Named { name, args } = &sty && name == "Result" && args.len() == 2 {
                                let bind_ty = if vname == "Ok" { &args[0] } else { &args[1] };
                                if let Some((_, bind)) = fields.first() && bind != "_" {
                                    next_scope.insert(bind.clone(), (bind_ty.clone(), Qty::Affine));
                                    if scrut_is_first {
                                        next_subterms.insert(bind.clone());
                                    }
                                }
                            } else {
                                return Err(DirtError::new("PatternTypeMismatch", format!("Result pattern cannot match {}", fmt_type(&sty)), None));
                            }
                        } else if ty == "Option" {
                            if let TypeExpr::Named { name, args } = &sty && name == "Option" && args.len() == 1 {
                                if vname == "Some" && let Some((_, bind)) = fields.first() && bind != "_" {
                                    next_scope.insert(bind.clone(), (args[0].clone(), Qty::Affine));
                                    if scrut_is_first {
                                        next_subterms.insert(bind.clone());
                                    }
                                }
                            } else {
                                return Err(DirtError::new("PatternTypeMismatch", format!("Option pattern cannot match {}", fmt_type(&sty)), None));
                            }
                        } else {
                            let q = env.resolve_name(ty, ns);
                            let scrut_q = match &sty {
                                TypeExpr::Named { name, .. } => env.resolve_name(name, ns),
                                _ => String::new(),
                            };
                            if q != scrut_q {
                                return Err(DirtError::new(
                                    "PatternTypeMismatch",
                                    format!("pattern '{}::{}' cannot match scrutinee of type {}", ty, vname, fmt_type(&sty)),
                                    None,
                                ));
                            }
                            if let Some(variants) = env.enums.get(&q) {
                                let vdef = variants.iter().find(|v| v.name == vname).ok_or_else(|| {
                                    DirtError::new("UnknownVariant", format!("enum '{}' has no variant '{}'", ty, vname), None)
                                })?;
                                for (fname, bind) in fields {
                                    let (_, fty) = vdef.fields.iter().find(|(f, _)| f == fname).ok_or_else(|| {
                                        DirtError::new("UnknownField", format!("variant '{}' has no field '{}'", vname, fname), None)
                                    })?;
                                    if bind != "_" {
                                        next_scope.insert(bind.clone(), (fty.clone(), Qty::Affine));
                                        if scrut_is_first {
                                            next_subterms.insert(bind.clone());
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
                let arm_ty = check_expr(
                    &arm.body,
                    result_ty.as_ref(),
                    enclosing_ret,
                    &next_scope,
                    allowed_effects,
                    env,
                    ns,
                    self_fn_qual,
                    first_param,
                    in_spec,
                    &mut next_subterms,
                    uses,
                    holes,
                )?;
                if let Some(prev) = &result_ty {
                    if !type_eq(&arm_ty, prev, env, ns) {
                        return Err(DirtError::new(
                            "TypeMismatch",
                            format!("match arm type {} disagrees with {}", fmt_type(&arm_ty), fmt_type(prev)),
                            None,
                        ));
                    }
                } else {
                    result_ty = Some(arm_ty);
                }
            }

            // P0 #4: Strict exhaustiveness check — integers & strings MUST have a wildcard/var arm!
            if !has_wildcard {
                match &sty {
                    TypeExpr::Named { name, .. } => match name.as_str() {
                        "Bool" => {
                            if !covered_variants.contains("true") || !covered_variants.contains("false") {
                                return Err(DirtError::new("NonExhaustiveMatch", "Bool match must cover true and false", None));
                            }
                        }
                        "Result" => {
                            if !covered_variants.contains("Ok") || !covered_variants.contains("Err") {
                                return Err(DirtError::new("NonExhaustiveMatch", "Result match must cover Ok and Err", None));
                            }
                        }
                        "Option" => {
                            if !covered_variants.contains("Some") || !covered_variants.contains("None") {
                                return Err(DirtError::new("NonExhaustiveMatch", "Option match must cover Some and None", None));
                            }
                        }
                        "U8" | "U32" | "U64" | "I64" | "Nat" | "String" => {
                            return Err(DirtError::new(
                                "NonExhaustiveMatch",
                                format!("match on {} must include a wildcard `_` arm", name),
                                Some("add `_ => ...`"),
                            ));
                        }
                        _ => {
                            let q = env.resolve_name(name, ns);
                            if let Some(variants) = env.enums.get(&q) {
                                let missing: Vec<&str> = variants
                                    .iter()
                                    .filter(|v| !covered_variants.contains(&v.name))
                                    .map(|v| v.name.as_str())
                                    .collect();
                                if !missing.is_empty() {
                                    return Err(DirtError::new(
                                        "NonExhaustiveMatch",
                                        format!("match on '{}' missing variants: {}", name, missing.join(", ")),
                                        None,
                                    ));
                                }
                            } else {
                                return Err(DirtError::new(
                                    "NonExhaustiveMatch",
                                    format!("match on '{}' requires a wildcard `_` arm", name),
                                    None,
                                ));
                            }
                        }
                    },
                    TypeExpr::ErrorUnion(_) => {
                        return Err(DirtError::new(
                            "NonExhaustiveMatch",
                            "match on error union requires a wildcard `_` arm",
                            None,
                        ));
                    }
                }
            }

            Ok(result_ty.unwrap())
        }
        ExprKind::Provide { layer, body } => {
            let lq = env.resolve_name(layer, ns);
            if in_spec && env.extern_layers.contains(&lq) {
                return Err(DirtError::new(
                    "ExternLayerInPure",
                    format!("extern layer '{}' cannot be provided inside a law or proof", layer),
                    Some("use a pure model layer (e.g., PureClock, PureMemFs) inside laws"),
                ));
            }
            let (eff_name, _) = env.layers.get(&lq).ok_or_else(|| {
                DirtError::new("UnknownLayer", format!("unknown layer '{}'", layer), None)
            })?;
            let l_ns = lq.rsplit_once('.').map(|(p, _)| p);
            let eff_q = env.resolve_name(eff_name, l_ns);
            let mut next_effs = allowed_effects.clone();
            next_effs.insert(eff_q);
            check_expr(body, expected, enclosing_ret, scope, &next_effs, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)
        }
        ExprKind::Assert { cond, rest } => {
            let bty = TypeExpr::Named { name: "Bool".into(), args: vec![] };
            let cty = check_expr(cond, Some(&bty), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
            if !type_eq(&cty, &bty, env, ns) {
                return Err(DirtError::new("TypeMismatch", "assert condition must be Bool", None));
            }
            check_expr(rest, expected, enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)
        }
        ExprKind::Try(inner) => {
            // P1 #8: `?` MUST validate against the enclosing function's Result<_, RetErr> return type!
            let ity = check_expr(inner, None, enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
            let TypeExpr::Named { name, args } = ity else {
                return Err(DirtError::new("TypeError", "'?' requires a Result<T, E> expression", None));
            };
            if name != "Result" || args.len() != 2 {
                return Err(DirtError::new("TypeError", "'?' requires a Result<T, E> expression", None));
            }
            let Some(TypeExpr::Named { name: rname, args: rargs }) = enclosing_ret else {
                return Err(DirtError::new(
                    "InvalidTry",
                    "'?' can only be used inside a function returning Result<T, E>",
                    None,
                ));
            };
            if rname != "Result" || rargs.len() != 2 || !type_eq(&args[1], &rargs[1], env, ns) {
                return Err(DirtError::new(
                    "InvalidTry",
                    format!(
                        "'?' error type {} does not match enclosing return type {}",
                        fmt_type(&args[1]),
                        fmt_type(enclosing_ret.unwrap())
                    ),
                    None,
                ));
            }
            Ok(args[0].clone())
        }
        ExprKind::Rewrite { eq_proof, body } => {
            // P1 #8: Require actual equality witness (`{==}`), never arbitrary non-proof expressions!
            if !matches!(eq_proof.kind, ExprKind::Refl) {
                return Err(DirtError::new(
                    "InvalidRewrite",
                    "rewrite requires a valid equality witness ({==})",
                    None,
                ));
            }
            let _ = check_expr(eq_proof, None, enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, true, subterms, uses, holes)?;
            check_expr(body, expected, enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)
        }
    }
}

fn expr_guarantees_pos(expr: &Expr, fp: &str, branch: bool) -> bool {
    match &expr.kind {
        ExprKind::BinOp { op, lhs, rhs } => {
            let direct = matches!(&lhs.kind, ExprKind::Var(v) if v == fp)
                && matches!(&rhs.kind, ExprKind::LitU64(0));
            if direct {
                return (*op == BinOp::Eq && !branch) || ((*op == BinOp::Gt || *op == BinOp::Ne) && branch);
            }
            if *op == BinOp::Or && !branch {
                return expr_guarantees_pos(lhs, fp, false) || expr_guarantees_pos(rhs, fp, false);
            }
            if *op == BinOp::And && branch {
                return expr_guarantees_pos(lhs, fp, true) || expr_guarantees_pos(rhs, fp, true);
            }
            false
        }
        _ => false,
    }
}

fn fn_uses_extern_layer_transitive(qual: &str, env: &ModuleEnv, visited: &mut HashSet<String>) -> bool {
    if !visited.insert(qual.to_string()) {
        return false;
    }
    let Some(Decl::Fn { body, .. }) = env.fns.get(qual) else {
        return false;
    };
    let ns = qual.rsplit_once('.').map(|(p, _)| p);
    expr_uses_extern_layer_transitive(body, env, ns, visited)
}

fn expr_uses_extern_layer_transitive(
    expr: &Expr,
    env: &ModuleEnv,
    ns: Option<&str>,
    visited: &mut HashSet<String>,
) -> bool {
    match &expr.kind {
        ExprKind::Provide { layer, body } => {
            let lq = env.resolve_name(layer, ns);
            env.extern_layers.contains(&lq) || expr_uses_extern_layer_transitive(body, env, ns, visited)
        }
        ExprKind::Call { callee, args } => {
            let q = env.resolve_name(callee, ns);
            fn_uses_extern_layer_transitive(&q, env, visited)
                || args.iter().any(|a| expr_uses_extern_layer_transitive(a, env, ns, visited))
        }
        ExprKind::BinOp { lhs, rhs, .. } => {
            expr_uses_extern_layer_transitive(lhs, env, ns, visited)
                || expr_uses_extern_layer_transitive(rhs, env, ns, visited)
        }
        ExprKind::MethodCall { recv, args, .. } => {
            expr_uses_extern_layer_transitive(recv, env, ns, visited)
                || args.iter().any(|a| expr_uses_extern_layer_transitive(a, env, ns, visited))
        }
        ExprKind::Ctor { fields, .. } => fields
            .iter()
            .any(|(_, e)| expr_uses_extern_layer_transitive(e, env, ns, visited)),
        ExprKind::FieldAccess { base, .. } | ExprKind::Try(base) => {
            expr_uses_extern_layer_transitive(base, env, ns, visited)
        }
        ExprKind::Let { value, body, .. } => {
            expr_uses_extern_layer_transitive(value, env, ns, visited)
                || expr_uses_extern_layer_transitive(body, env, ns, visited)
        }
        ExprKind::Match { scrutinee, arms } => {
            expr_uses_extern_layer_transitive(scrutinee, env, ns, visited)
                || arms
                    .iter()
                    .any(|a| expr_uses_extern_layer_transitive(&a.body, env, ns, visited))
        }
        ExprKind::Assert { cond, rest } => {
            expr_uses_extern_layer_transitive(cond, env, ns, visited)
                || expr_uses_extern_layer_transitive(rest, env, ns, visited)
        }
        ExprKind::Rewrite { eq_proof, body } => {
            expr_uses_extern_layer_transitive(eq_proof, env, ns, visited)
                || expr_uses_extern_layer_transitive(body, env, ns, visited)
        }
        _ => false,
    }
}

#[allow(clippy::too_many_arguments)]
fn check_ctor_fields(
    ctor_name: &str,
    expected_fields: &[(String, TypeExpr)],
    provided: &[(String, Expr)],
    enclosing_ret: Option<&TypeExpr>,
    scope: &HashMap<String, (TypeExpr, Qty)>,
    allowed_effects: &HashSet<String>,
    env: &ModuleEnv,
    ns: Option<&str>,
    self_fn_qual: Option<&str>,
    first_param: Option<&str>,
    in_spec: bool,
    subterms: &mut HashSet<String>,
    uses: &mut HashMap<String, usize>,
    holes: &mut Vec<HoleInfo>,
) -> Result<(), DirtError> {
    if expected_fields.len() != provided.len() {
        return Err(DirtError::new(
            "FieldCountMismatch",
            format!("'{}' expects {} fields, got {}", ctor_name, expected_fields.len(), provided.len()),
            None,
        ));
    }
    for (fname, fexpr) in provided {
        let (_, fty) = expected_fields.iter().find(|(ef, _)| ef == fname).ok_or_else(|| {
            DirtError::new("UnknownField", format!("'{}' has no field '{}'", ctor_name, fname), None)
        })?;
        let got = check_expr(fexpr, Some(fty), enclosing_ret, scope, allowed_effects, env, ns, self_fn_qual, first_param, in_spec, subterms, uses, holes)?;
        if !type_eq(&got, fty, env, ns) {
            return Err(DirtError::new(
                "TypeMismatch",
                format!("field '{}' on '{}' expected {}, got {}", fname, ctor_name, fmt_type(fty), fmt_type(&got)),
                None,
            ));
        }
    }
    Ok(())
}
