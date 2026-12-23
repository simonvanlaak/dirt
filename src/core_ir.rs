use std::collections::BTreeSet;

use crate::ast::{BinOp, Decl, Expr, ExprKind, Pattern, Qty, TypeExpr};
use crate::check::ModuleEnv;

/// Unified, name-resolved, width-annotated Core IR (Stage 1.1).
/// Produced by elaboration from `Decl` + `ModuleEnv` so hashing, Z3 lowering,
/// reference evaluation, Perceus reuse analysis, and C99/WASM codegen share
/// ONE authoritative representation of resolved names, concrete types, and effects.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct CoreExpr {
    pub node_id: u32,
    pub ty: TypeExpr,
    pub kind: CoreExprKind,
}

#[allow(dead_code)]
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum CoreExprKind {
    Var(String),
    LitBool(bool),
    LitU8(u8),
    LitU32(u32),
    LitU64(u64),
    LitI64(i64),
    LitF64(u64), // IEEE-754 bit pattern for deterministic hashing/equality
    LitStr(String),
    LitUnit,
    BinOp {
        op: BinOp,
        lhs: Box<CoreExpr>,
        rhs: Box<CoreExpr>,
    },
    MethodCall {
        recv: Box<CoreExpr>,
        method: String,
        args: Vec<CoreExpr>,
    },
    Call {
        resolved_callee: String,
        is_effect_op: bool,
        args: Vec<CoreExpr>,
    },
    Ctor {
        resolved_ty: String,
        variant: Option<String>,
        fields: Vec<(String, CoreExpr)>,
    },
    FieldAccess {
        base: Box<CoreExpr>,
        field: String,
    },
    Let {
        name: String,
        value: Box<CoreExpr>,
        body: Box<CoreExpr>,
    },
    Match {
        scrutinee: Box<CoreExpr>,
        arms: Vec<CoreMatchArm>,
    },
    Provide {
        resolved_layer: String,
        resolved_effect: String,
        body: Box<CoreExpr>,
    },
    Assert {
        cond: Box<CoreExpr>,
        rest: Box<CoreExpr>,
    },
    Try(Box<CoreExpr>),
    Rewrite {
        eq_proof: Box<CoreExpr>,
        body: Box<CoreExpr>,
    },
    Refl,
    Hole(String),
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct CoreMatchArm {
    pub pat: Pattern,
    pub body: CoreExpr,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct CoreFn {
    pub qual_name: String,
    pub export: bool,
    pub type_params: Vec<String>,
    pub budget: Option<u64>,
    pub params: Vec<(String, TypeExpr, Qty)>,
    pub ret: TypeExpr,
    pub resolved_effects: BTreeSet<String>,
    pub body: CoreExpr,
}

/// Elaborate a checked expression into the unified resolved Core IR.
pub fn elaborate_expr(
    expr: &Expr,
    ty: TypeExpr,
    env: &ModuleEnv,
    ns: Option<&str>,
) -> CoreExpr {
    let kind = match &expr.kind {
        ExprKind::Var(v) => CoreExprKind::Var(v.clone()),
        ExprKind::SelfRef => CoreExprKind::Var("self".into()),
        ExprKind::LitBool(b) => CoreExprKind::LitBool(*b),
        ExprKind::LitU64(n) => match &ty {
            TypeExpr::Named { name, .. } if name == "U8" => CoreExprKind::LitU8(*n as u8),
            TypeExpr::Named { name, .. } if name == "U32" => CoreExprKind::LitU32(*n as u32),
            _ => CoreExprKind::LitU64(*n),
        },
        ExprKind::LitI64(n) => CoreExprKind::LitI64(*n),
        ExprKind::LitStr(s) => CoreExprKind::LitStr(s.clone()),
        ExprKind::LitUnit => CoreExprKind::LitUnit,
        ExprKind::Refl => CoreExprKind::Refl,
        ExprKind::Hole(h) => CoreExprKind::Hole(h.clone()),
        ExprKind::BinOp { op, lhs, rhs } => CoreExprKind::BinOp {
            op: *op,
            lhs: Box::new(elaborate_expr(lhs, ty.clone(), env, ns)),
            rhs: Box::new(elaborate_expr(rhs, ty.clone(), env, ns)),
        },
        ExprKind::MethodCall { recv, method, args } => CoreExprKind::MethodCall {
            recv: Box::new(elaborate_expr(recv, ty.clone(), env, ns)),
            method: method.clone(),
            args: args.iter().map(|a| elaborate_expr(a, ty.clone(), env, ns)).collect(),
        },
        ExprKind::Call { callee, args } => {
            let (resolved_callee, is_effect_op) = if let Some((eff_part, m)) = callee.rsplit_once('.') {
                let eq = env.resolve_name(eff_part, ns);
                if env.effects.contains_key(&eq) {
                    (format!("{}.{}", eq, m), true)
                } else {
                    (env.resolve_name(callee, ns), false)
                }
            } else {
                (env.resolve_name(callee, ns), false)
            };
            CoreExprKind::Call {
                resolved_callee,
                is_effect_op,
                args: args.iter().map(|a| elaborate_expr(a, ty.clone(), env, ns)).collect(),
            }
        }
        ExprKind::Ctor { ty: cty, variant, fields } => {
            let resolved_ty = if matches!(cty.as_str(), "Result" | "Option" | "Box" | "Array" | "Map" | "Bytes") {
                cty.clone()
            } else {
                env.resolve_name(cty, ns)
            };
            CoreExprKind::Ctor {
                resolved_ty,
                variant: variant.clone(),
                fields: fields
                    .iter()
                    .map(|(k, v)| (k.clone(), elaborate_expr(v, ty.clone(), env, ns)))
                    .collect(),
            }
        }
        ExprKind::FieldAccess { base, field } => CoreExprKind::FieldAccess {
            base: Box::new(elaborate_expr(base, ty.clone(), env, ns)),
            field: field.clone(),
        },
        ExprKind::Let { name, value, body, .. } => CoreExprKind::Let {
            name: name.clone(),
            value: Box::new(elaborate_expr(value, ty.clone(), env, ns)),
            body: Box::new(elaborate_expr(body, ty.clone(), env, ns)),
        },
        ExprKind::Match { scrutinee, arms } => CoreExprKind::Match {
            scrutinee: Box::new(elaborate_expr(scrutinee, ty.clone(), env, ns)),
            arms: arms
                .iter()
                .map(|a| CoreMatchArm {
                    pat: a.pat.clone(),
                    body: elaborate_expr(&a.body, ty.clone(), env, ns),
                })
                .collect(),
        },
        ExprKind::Provide { layer, body } => {
            let resolved_layer = env.resolve_name(layer, ns);
            let resolved_effect = env
                .layers
                .get(&resolved_layer)
                .map(|(e, _)| {
                    let l_ns = resolved_layer.rsplit_once('.').map(|(p, _)| p);
                    env.resolve_name(e, l_ns)
                })
                .unwrap_or_default();
            CoreExprKind::Provide {
                resolved_layer,
                resolved_effect,
                body: Box::new(elaborate_expr(body, ty.clone(), env, ns)),
            }
        }
        ExprKind::Assert { cond, rest } => CoreExprKind::Assert {
            cond: Box::new(elaborate_expr(cond, TypeExpr::Named { name: "Bool".into(), args: vec![] }, env, ns)),
            rest: Box::new(elaborate_expr(rest, ty.clone(), env, ns)),
        },
        ExprKind::Try(inner) => CoreExprKind::Try(Box::new(elaborate_expr(inner, ty.clone(), env, ns))),
        ExprKind::Rewrite { eq_proof, body } => CoreExprKind::Rewrite {
            eq_proof: Box::new(elaborate_expr(eq_proof, ty.clone(), env, ns)),
            body: Box::new(elaborate_expr(body, ty.clone(), env, ns)),
        },
    };
    CoreExpr {
        node_id: expr.node_id,
        ty,
        kind,
    }
}

/// Elaborate a checked `Decl::Fn` into `CoreFn`.
pub fn elaborate_fn(qual: &str, decl: &Decl, env: &ModuleEnv) -> Option<CoreFn> {
    let Decl::Fn { name: _, export, type_params, budget, params, ret, effects, body } = decl else {
        return None;
    };
    let ns = qual.rsplit_once('.').map(|(p, _)| p);
    let resolved_effects = effects.iter().map(|e| env.resolve_name(e, ns)).collect();
    Some(CoreFn {
        qual_name: qual.to_string(),
        export: *export,
        type_params: type_params.clone(),
        budget: *budget,
        params: params.iter().map(|p| (p.name.clone(), p.ty.clone(), p.qty)).collect(),
        ret: ret.clone(),
        resolved_effects,
        body: elaborate_expr(body, ret.clone(), env, ns),
    })
}
