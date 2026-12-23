use std::collections::{BTreeSet, HashMap};

use crate::ast::{BinOp, Decl, Expr, ExprKind, MethodImpl, Pattern, Qty, TypeExpr};
use crate::check::ModuleEnv;

/// Unified, name-resolved, width-annotated Core IR (Stage 1.1+).
/// Produced by type-directed elaboration from `Decl` + `ModuleEnv` so Z3 lowering,
/// reference evaluation, Perceus reuse analysis, and C99/WASM codegen share ONE
/// authoritative representation of resolved names, concrete operand/binding types,
/// shadowing, and effect capabilities.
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
        reusable: bool,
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
    pub bindings: Vec<(String, TypeExpr)>,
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

#[allow(dead_code)]
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct CoreLaw {
    pub qual_name: String,
    pub params: Vec<(String, TypeExpr, Qty)>,
    pub lhs: CoreExpr,
    pub rhs: CoreExpr,
}

#[allow(dead_code)]
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct CoreLayerMethod {
    pub layer_qual: String,
    pub name: String,
    pub params: Vec<(String, TypeExpr, Qty)>,
    pub ret: TypeExpr,
    pub body: CoreExpr,
}

fn named_ty(name: &str) -> TypeExpr {
    TypeExpr::Named {
        name: name.into(),
        args: vec![],
    }
}

pub fn unknown_ty() -> TypeExpr {
    named_ty("<unknown>")
}

pub fn is_unknown_ty(ty: &TypeExpr) -> bool {
    matches!(ty, TypeExpr::Named { name, .. } if name == "<unknown>")
}

fn is_int_ty(ty: &TypeExpr) -> bool {
    matches!(
        ty,
        TypeExpr::Named { name, .. } if matches!(name.as_str(), "U8" | "U32" | "U64" | "I64" | "Nat")
    )
}

/// Type-directed elaboration of a checked expression into the unified Core IR.
pub fn elaborate_expr(
    expr: &Expr,
    expected: Option<&TypeExpr>,
    var_types: &HashMap<String, TypeExpr>,
    env: &ModuleEnv,
    ns: Option<&str>,
) -> CoreExpr {
    let (ty, kind) = match &expr.kind {
        ExprKind::Var(v) => {
            let t = var_types
                .get(v)
                .cloned()
                .or_else(|| expected.cloned())
                .unwrap_or_else(unknown_ty);
            (t, CoreExprKind::Var(v.clone()))
        }
        ExprKind::SelfRef => {
            let t = expected.cloned().unwrap_or_else(unknown_ty);
            (t, CoreExprKind::Var("self".into()))
        }
        ExprKind::LitBool(b) => (named_ty("Bool"), CoreExprKind::LitBool(*b)),
        ExprKind::LitU64(n) => match expected {
            Some(TypeExpr::Named { name, .. }) if name == "U8" => {
                (named_ty("U8"), CoreExprKind::LitU8(*n as u8))
            }
            Some(TypeExpr::Named { name, .. }) if name == "U32" => {
                (named_ty("U32"), CoreExprKind::LitU32(*n as u32))
            }
            Some(TypeExpr::Named { name, .. }) if name == "Nat" => {
                (named_ty("Nat"), CoreExprKind::LitU64(*n))
            }
            Some(TypeExpr::Named { name, .. }) if name == "I64" => {
                (named_ty("I64"), CoreExprKind::LitI64(*n as i64))
            }
            _ => (named_ty("U64"), CoreExprKind::LitU64(*n)),
        },
        ExprKind::LitI64(n) => (named_ty("I64"), CoreExprKind::LitI64(*n)),
        ExprKind::LitStr(s) => (named_ty("String"), CoreExprKind::LitStr(s.clone())),
        ExprKind::LitUnit => (named_ty("Unit"), CoreExprKind::LitUnit),
        ExprKind::Refl => (expected.cloned().unwrap_or_else(unknown_ty), CoreExprKind::Refl),
        ExprKind::Hole(h) => (
            expected.cloned().unwrap_or_else(unknown_ty),
            CoreExprKind::Hole(h.clone()),
        ),
        ExprKind::BinOp { op, lhs, rhs } => {
            let op_exp = if *op == BinOp::Add {
                expected
            } else if matches!(op, BinOp::And | BinOp::Or) {
                Some(&named_ty("Bool"))
            } else {
                None
            };
            let mut l = elaborate_expr(lhs, op_exp, var_types, env, ns);
            let r_exp = if matches!(op, BinOp::And | BinOp::Or) {
                Some(named_ty("Bool"))
            } else if !is_unknown_ty(&l.ty) && !matches!(lhs.kind, ExprKind::LitU64(_)) {
                Some(l.ty.clone())
            } else {
                op_exp.cloned()
            };
            let r = elaborate_expr(rhs, r_exp.as_ref(), var_types, env, ns);
            // If lhs was an unannotated integer literal and rhs has a concrete integer width (e.g. `0 == x` for `x: U8`),
            // re-elaborate lhs with rhs's width so both sides agree!
            if matches!(lhs.kind, ExprKind::LitU64(_)) && is_int_ty(&r.ty) && l.ty != r.ty {
                l = elaborate_expr(lhs, Some(&r.ty), var_types, env, ns);
            }
            let out_ty = if *op == BinOp::Add {
                if !is_unknown_ty(&l.ty) {
                    l.ty.clone()
                } else {
                    expected.cloned().unwrap_or_else(|| named_ty("U64"))
                }
            } else {
                named_ty("Bool")
            };
            (
                out_ty,
                CoreExprKind::BinOp {
                    op: *op,
                    lhs: Box::new(l),
                    rhs: Box::new(r),
                },
            )
        }
        ExprKind::MethodCall { recv, method, args } => {
            let r = elaborate_expr(recv, None, var_types, env, ns);
            let rty = r.ty.clone();
            let cargs: Vec<CoreExpr> = match method.as_str() {
                "wrap_add" | "wrap_sub" | "wrap_mul" | "sat_add" | "sat_sub" | "sat_mul"
                | "checked_add" | "checked_sub" | "bit_and" | "bit_or" | "bit_xor" | "shl"
                | "shr" => args
                    .iter()
                    .map(|a| elaborate_expr(a, Some(&rty), var_types, env, ns))
                    .collect(),
                "push" => {
                    let elem_ty = match &rty {
                        TypeExpr::Named { name, args: targs }
                            if name == "Array" && targs.len() == 1 =>
                        {
                            Some(&targs[0])
                        }
                        _ => None,
                    };
                    args.iter()
                        .map(|a| elaborate_expr(a, elem_ty, var_types, env, ns))
                        .collect()
                }
                "set" => {
                    let elem_ty = match &rty {
                        TypeExpr::Named { name, args: targs }
                            if name == "Array" && targs.len() == 1 =>
                        {
                            Some(&targs[0])
                        }
                        _ => None,
                    };
                    let u64_ty = named_ty("U64");
                    args.iter()
                        .enumerate()
                        .map(|(i, a)| {
                            let exp = if i == 0 { Some(&u64_ty) } else { elem_ty };
                            elaborate_expr(a, exp, var_types, env, ns)
                        })
                        .collect()
                }
                "insert" => {
                    let (k_ty, v_ty) = match &rty {
                        TypeExpr::Named { name, args: targs }
                            if name == "Map" && targs.len() == 2 =>
                        {
                            (Some(&targs[0]), Some(&targs[1]))
                        }
                        _ => (None, None),
                    };
                    args.iter()
                        .enumerate()
                        .map(|(i, a)| {
                            let exp = if i == 0 { k_ty } else { v_ty };
                            elaborate_expr(a, exp, var_types, env, ns)
                        })
                        .collect()
                }
                _ => args
                    .iter()
                    .map(|a| elaborate_expr(a, None, var_types, env, ns))
                    .collect(),
            };
            let out_ty = match method.as_str() {
                "wrap_add" | "wrap_sub" | "wrap_mul" | "sat_add" | "sat_sub" | "sat_mul"
                | "bit_and" | "bit_or" | "bit_xor" | "shl" | "shr" | "push" | "set" | "insert" => {
                    rty.clone()
                }
                "checked_add" | "checked_sub" => TypeExpr::Named {
                    name: "Option".into(),
                    args: vec![rty.clone()],
                },
                "len" | "byte_at" | "get_u64" | "next_u64" => named_ty("U64"),
                "next_u32" => named_ty("U32"),
                "next_bool" | "contains" | "starts_with" | "is_uint" => named_ty("Bool"),
                "concat" | "slice" | "strip_quoted" | "extract_between" | "get_str"
                | "escape_c" | "to_str" => named_ty("String"),
                "get" => match &rty {
                    TypeExpr::Named { name, args: targs }
                        if name == "Array" && targs.len() == 1 =>
                    {
                        TypeExpr::Named {
                            name: "Option".into(),
                            args: vec![targs[0].clone()],
                        }
                    }
                    TypeExpr::Named { name, args: targs }
                        if name == "Map" && targs.len() == 2 =>
                    {
                        TypeExpr::Named {
                            name: "Option".into(),
                            args: vec![targs[1].clone()],
                        }
                    }
                    _ => expected.cloned().unwrap_or_else(unknown_ty),
                },
                "unbox" => match &rty {
                    TypeExpr::Named { name, args: targs }
                        if name == "Box" && targs.len() == 1 =>
                    {
                        targs[0].clone()
                    }
                    _ => expected.cloned().unwrap_or_else(unknown_ty),
                },
                _ => expected.cloned().unwrap_or_else(unknown_ty),
            };
            (
                out_ty,
                CoreExprKind::MethodCall {
                    recv: Box::new(r),
                    method: method.clone(),
                    args: cargs,
                },
            )
        }
        ExprKind::Call { callee, args } => {
            let (resolved_callee, is_effect_op, param_tys, ret_ty) =
                if let Some((eff_part, m)) = callee.rsplit_once('.') {
                    let eq = env.resolve_name(eff_part, ns);
                    if let Some(sigs) = env.effects.get(&eq) {
                        let sig = sigs.iter().find(|s| s.name == m);
                        let ptys = sig
                            .map(|s| s.params.iter().map(|p| p.ty.clone()).collect())
                            .unwrap_or_default();
                        let rty = sig
                            .map(|s| s.ret.clone())
                            .or_else(|| expected.cloned())
                            .unwrap_or_else(unknown_ty);
                        (format!("{}.{}", eq, m), true, ptys, rty)
                    } else {
                        let q = env.resolve_name(callee, ns);
                        let (ptys, rty) = match env.fns.get(&q) {
                            Some(Decl::Fn { params, ret, .. }) => (
                                params.iter().map(|p| p.ty.clone()).collect(),
                                ret.clone(),
                            ),
                            _ => (vec![], expected.cloned().unwrap_or_else(unknown_ty)),
                        };
                        (q, false, ptys, rty)
                    }
                } else {
                    let q = env.resolve_name(callee, ns);
                    let (ptys, rty) = match env.fns.get(&q) {
                        Some(Decl::Fn { params, ret, .. }) => (
                            params.iter().map(|p| p.ty.clone()).collect(),
                            ret.clone(),
                        ),
                        _ => (vec![], expected.cloned().unwrap_or_else(unknown_ty)),
                    };
                    (q, false, ptys, rty)
                };
            let cargs = args
                .iter()
                .enumerate()
                .map(|(i, a)| elaborate_expr(a, param_tys.get(i), var_types, env, ns))
                .collect();
            (
                ret_ty,
                CoreExprKind::Call {
                    resolved_callee,
                    is_effect_op,
                    args: cargs,
                },
            )
        }
        ExprKind::Ctor { ty: cty, variant, fields } => {
            let is_builtin = matches!(
                cty.as_str(),
                "Result" | "Option" | "Box" | "Array" | "Map" | "Bytes"
            );
            let resolved_ty = if is_builtin {
                cty.clone()
            } else {
                env.resolve_name(cty, ns)
            };

            let out_ty = if cty == "Bytes" {
                named_ty("Bytes")
            } else if is_builtin {
                match expected {
                    Some(TypeExpr::Named { name, .. }) if name == cty => expected.unwrap().clone(),
                    _ => TypeExpr::Named {
                        name: cty.clone(),
                        args: vec![],
                    },
                }
            } else {
                match expected {
                    Some(TypeExpr::Named { name, args })
                        if env.resolve_name(name, ns) == resolved_ty =>
                    {
                        TypeExpr::Named {
                            name: name.clone(),
                            args: args.clone(),
                        }
                    }
                    _ => TypeExpr::Named {
                        name: cty.clone(),
                        args: vec![],
                    },
                }
            };

            let cfields: Vec<(String, CoreExpr)> = if cty == "Result" {
                let (ok_ty, err_ty) = match expected {
                    Some(TypeExpr::Named { name, args }) if name == "Result" && args.len() == 2 => {
                        (Some(&args[0]), Some(&args[1]))
                    }
                    _ => (None, None),
                };
                let inner_exp = if variant.as_deref() == Some("Ok") {
                    ok_ty
                } else {
                    err_ty
                };
                fields
                    .iter()
                    .map(|(k, v)| (k.clone(), elaborate_expr(v, inner_exp, var_types, env, ns)))
                    .collect()
            } else if cty == "Option" {
                let inner_exp = match expected {
                    Some(TypeExpr::Named { name, args }) if name == "Option" && args.len() == 1 => {
                        Some(&args[0])
                    }
                    _ => None,
                };
                fields
                    .iter()
                    .map(|(k, v)| (k.clone(), elaborate_expr(v, inner_exp, var_types, env, ns)))
                    .collect()
            } else if cty == "Box" {
                let inner_exp = match expected {
                    Some(TypeExpr::Named { name, args }) if name == "Box" && args.len() == 1 => {
                        Some(&args[0])
                    }
                    _ => None,
                };
                fields
                    .iter()
                    .map(|(k, v)| (k.clone(), elaborate_expr(v, inner_exp, var_types, env, ns)))
                    .collect()
            } else if let Some(vname) = variant {
                let fdefs = env
                    .enums
                    .get(&resolved_ty)
                    .and_then(|vs| vs.iter().find(|v| &v.name == vname))
                    .map(|v| &v.fields);
                fields
                    .iter()
                    .map(|(k, v)| {
                        let fexp = fdefs.and_then(|fs| fs.iter().find(|(fnm, _)| fnm == k).map(|(_, t)| t));
                        (k.clone(), elaborate_expr(v, fexp, var_types, env, ns))
                    })
                    .collect()
            } else {
                let fdefs = env
                    .structs
                    .get(&resolved_ty)
                    .or_else(|| env.errors.get(&resolved_ty).map(|(_, f)| f));
                fields
                    .iter()
                    .map(|(k, v)| {
                        let fexp = fdefs.and_then(|fs| fs.iter().find(|(fnm, _)| fnm == k).map(|(_, t)| t));
                        (k.clone(), elaborate_expr(v, fexp, var_types, env, ns))
                    })
                    .collect()
            };

            (
                out_ty,
                CoreExprKind::Ctor {
                    resolved_ty,
                    variant: variant.clone(),
                    fields: cfields,
                },
            )
        }
        ExprKind::FieldAccess { base, field } => {
            let b = elaborate_expr(base, None, var_types, env, ns);
            let fty = if let TypeExpr::Named { name, .. } = &b.ty {
                let q = env.resolve_name(name, ns);
                env.structs
                    .get(&q)
                    .or_else(|| env.errors.get(&q).map(|(_, f)| f))
                    .and_then(|fs| fs.iter().find(|(fnm, _)| fnm == field).map(|(_, t)| t.clone()))
            } else {
                None
            }
            .or_else(|| expected.cloned())
            .unwrap_or_else(unknown_ty);
            (
                fty,
                CoreExprKind::FieldAccess {
                    base: Box::new(b),
                    field: field.clone(),
                },
            )
        }
        ExprKind::Let {
            name,
            reusable,
            value,
            body,
        } => {
            let val_core = elaborate_expr(value, None, var_types, env, ns);
            let mut next_vars = var_types.clone();
            // Shadowing ALWAYS replaces any outer variable's type!
            next_vars.insert(name.clone(), val_core.ty.clone());
            let body_core = elaborate_expr(body, expected, &next_vars, env, ns);
            let out_ty = body_core.ty.clone();
            (
                out_ty,
                CoreExprKind::Let {
                    name: name.clone(),
                    reusable: *reusable,
                    value: Box::new(val_core),
                    body: Box::new(body_core),
                },
            )
        }
        ExprKind::Match { scrutinee, arms } => {
            let scr_core = elaborate_expr(scrutinee, None, var_types, env, ns);
            let mut core_arms = Vec::with_capacity(arms.len());
            for arm in arms {
                let mut next_vars = var_types.clone();
                let mut bindings = Vec::new();
                match &arm.pat {
                    Pattern::Var(v) => {
                        next_vars.insert(v.clone(), scr_core.ty.clone());
                        bindings.push((v.clone(), scr_core.ty.clone()));
                    }
                    Pattern::Ctor { ty, variant, fields } => {
                        let vname = variant.as_deref().unwrap_or("");
                        if ty == "Option" {
                            if vname == "Some"
                                && let Some((_, bind)) = fields.first()
                                && bind != "_"
                            {
                                let inner_ty = match &scr_core.ty {
                                    TypeExpr::Named { name, args }
                                        if name == "Option" && args.len() == 1 =>
                                    {
                                        args[0].clone()
                                    }
                                    _ => unknown_ty(),
                                };
                                next_vars.insert(bind.clone(), inner_ty.clone());
                                bindings.push((bind.clone(), inner_ty));
                            }
                        } else if ty == "Result" {
                            if let Some((_, bind)) = fields.first()
                                && bind != "_"
                            {
                                let inner_ty = match &scr_core.ty {
                                    TypeExpr::Named { name, args }
                                        if name == "Result" && args.len() == 2 =>
                                    {
                                        if vname == "Ok" {
                                            args[0].clone()
                                        } else {
                                            args[1].clone()
                                        }
                                    }
                                    _ => unknown_ty(),
                                };
                                next_vars.insert(bind.clone(), inner_ty.clone());
                                bindings.push((bind.clone(), inner_ty));
                            }
                        } else {
                            let q = env.resolve_name(ty, ns);
                            if let Some(variants) = env.enums.get(&q)
                                && let Some(vdef) = variants.iter().find(|v| v.name == vname)
                            {
                                for (fname, bind) in fields {
                                    if let Some((_, fty)) = vdef.fields.iter().find(|(f, _)| f == fname)
                                        && bind != "_"
                                    {
                                        next_vars.insert(bind.clone(), fty.clone());
                                        bindings.push((bind.clone(), fty.clone()));
                                    }
                                }
                            }
                        }
                    }
                    _ => {}
                }
                let body_core = elaborate_expr(&arm.body, expected, &next_vars, env, ns);
                core_arms.push(CoreMatchArm {
                    pat: arm.pat.clone(),
                    bindings,
                    body: body_core,
                });
            }
            let out_ty = expected
                .cloned()
                .or_else(|| core_arms.first().map(|a| a.body.ty.clone()))
                .unwrap_or_else(unknown_ty);
            (
                out_ty,
                CoreExprKind::Match {
                    scrutinee: Box::new(scr_core),
                    arms: core_arms,
                },
            )
        }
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
            let b = elaborate_expr(body, expected, var_types, env, ns);
            let out_ty = b.ty.clone();
            (
                out_ty,
                CoreExprKind::Provide {
                    resolved_layer,
                    resolved_effect,
                    body: Box::new(b),
                },
            )
        }
        ExprKind::Assert { cond, rest } => {
            let c = elaborate_expr(cond, Some(&named_ty("Bool")), var_types, env, ns);
            let r = elaborate_expr(rest, expected, var_types, env, ns);
            let out_ty = r.ty.clone();
            (
                out_ty,
                CoreExprKind::Assert {
                    cond: Box::new(c),
                    rest: Box::new(r),
                },
            )
        }
        ExprKind::Try(inner) => {
            let i = elaborate_expr(inner, None, var_types, env, ns);
            let out_ty = match &i.ty {
                TypeExpr::Named { name, args } if name == "Result" && args.len() == 2 => {
                    args[0].clone()
                }
                _ => expected.cloned().unwrap_or_else(unknown_ty),
            };
            (out_ty, CoreExprKind::Try(Box::new(i)))
        }
        ExprKind::Rewrite { eq_proof, body } => {
            let p = elaborate_expr(eq_proof, None, var_types, env, ns);
            let b = elaborate_expr(body, expected, var_types, env, ns);
            let out_ty = b.ty.clone();
            (
                out_ty,
                CoreExprKind::Rewrite {
                    eq_proof: Box::new(p),
                    body: Box::new(b),
                },
            )
        }
    };
    CoreExpr {
        node_id: expr.node_id,
        ty,
        kind,
    }
}

/// Elaborate a checked `Decl::Fn` into `CoreFn`.
pub fn elaborate_fn(qual: &str, decl: &Decl, env: &ModuleEnv) -> Option<CoreFn> {
    let Decl::Fn {
        name: _,
        export,
        type_params,
        budget,
        params,
        ret,
        effects,
        body,
    } = decl
    else {
        return None;
    };
    let ns = qual.rsplit_once('.').map(|(p, _)| p);
    let resolved_effects = effects.iter().map(|e| env.resolve_name(e, ns)).collect();
    let mut var_types = HashMap::new();
    for p in params {
        var_types.insert(p.name.clone(), p.ty.clone());
    }
    Some(CoreFn {
        qual_name: qual.to_string(),
        export: *export,
        type_params: type_params.clone(),
        budget: *budget,
        params: params
            .iter()
            .map(|p| (p.name.clone(), p.ty.clone(), p.qty))
            .collect(),
        ret: ret.clone(),
        resolved_effects,
        body: elaborate_expr(body, Some(ret), &var_types, env, ns),
    })
}

/// Elaborate a checked `Decl::Law` into `CoreLaw`.
pub fn elaborate_law(qual: &str, decl: &Decl, env: &ModuleEnv) -> Option<CoreLaw> {
    let Decl::Law {
        params, lhs, rhs, ..
    } = decl
    else {
        return None;
    };
    let ns = qual.rsplit_once('.').map(|(p, _)| p);
    let mut var_types = HashMap::new();
    for p in params {
        var_types.insert(p.name.clone(), p.ty.clone());
    }
    let mut l = elaborate_expr(lhs, None, &var_types, env, ns);
    let r_exp = if !is_unknown_ty(&l.ty) && !matches!(lhs.kind, ExprKind::LitU64(_)) {
        Some(l.ty.clone())
    } else {
        None
    };
    let r = elaborate_expr(rhs, r_exp.as_ref(), &var_types, env, ns);
    if matches!(lhs.kind, ExprKind::LitU64(_)) && is_int_ty(&r.ty) && l.ty != r.ty {
        l = elaborate_expr(lhs, Some(&r.ty), &var_types, env, ns);
    }
    Some(CoreLaw {
        qual_name: qual.to_string(),
        params: params
            .iter()
            .map(|p| (p.name.clone(), p.ty.clone(), p.qty))
            .collect(),
        lhs: l,
        rhs: r,
    })
}

/// Elaborate a checked `MethodImpl` into `CoreLayerMethod`.
pub fn elaborate_layer_method(
    layer_qual: &str,
    method: &MethodImpl,
    env: &ModuleEnv,
) -> CoreLayerMethod {
    let l_ns = layer_qual.rsplit_once('.').map(|(p, _)| p);
    let mut var_types = HashMap::new();
    for p in &method.params {
        var_types.insert(p.name.clone(), p.ty.clone());
    }
    CoreLayerMethod {
        layer_qual: layer_qual.to_string(),
        name: method.name.clone(),
        params: method
            .params
            .iter()
            .map(|p| (p.name.clone(), p.ty.clone(), p.qty))
            .collect(),
        ret: method.ret.clone(),
        body: elaborate_expr(&method.body, Some(&method.ret), &var_types, env, l_ns),
    }
}
