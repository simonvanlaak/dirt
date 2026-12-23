use std::collections::{BTreeMap, BTreeSet};

use crate::schema::CANONICAL_ROOT_ERRORS;
use crate::validate::DirtError;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Qty {
    Erased,   // -
    Affine,   // default (1)
    Reusable, // +
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Param {
    pub qty: Qty,
    pub name: String,
    pub ty: TypeExpr,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum TypeExpr {
    Named { name: String, args: Vec<TypeExpr> },
    ErrorUnion(Vec<TypeExpr>),
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct VariantDef {
    pub name: String,
    pub fields: Vec<(String, TypeExpr)>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum BinOp {
    Eq,
    Ne,
    Lt,
    Le,
    Gt,
    Ge,
    And,
    Or,
    Add,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Pattern {
    Wildcard,
    Var(String),
    LitBool(bool),
    LitU64(u64),
    Ctor {
        ty: String,
        variant: Option<String>,
        fields: Vec<(String, String)>, // (field_name, bind_name); for positional Ok(x) field_name="0"
    },
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct MatchArm {
    pub pat: Pattern,
    pub body: Expr,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Expr {
    pub node_id: u32,
    pub kind: ExprKind,
}

#[allow(dead_code)]
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct MethodSig {
    pub name: String,
    pub params: Vec<Param>,
    pub ret: TypeExpr,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct MethodImpl {
    pub name: String,
    pub params: Vec<Param>,
    pub ret: TypeExpr,
    pub body: Expr,
}

#[allow(dead_code)]
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum ExprKind {
    Var(String),
    SelfRef,
    LitBool(bool),
    LitU64(u64),
    LitI64(i64),
    LitStr(String),
    LitUnit,
    BinOp {
        op: BinOp,
        lhs: Box<Expr>,
        rhs: Box<Expr>,
    },
    MethodCall {
        recv: Box<Expr>,
        method: String,
        args: Vec<Expr>,
    },
    Call {
        callee: String,
        args: Vec<Expr>,
    },
    Ctor {
        ty: String,
        variant: Option<String>,
        fields: Vec<(String, Expr)>,
    },
    FieldAccess {
        base: Box<Expr>,
        field: String,
    },
    Let {
        name: String,
        reusable: bool,
        value: Box<Expr>,
        body: Box<Expr>,
    },
    Match {
        scrutinee: Box<Expr>,
        arms: Vec<MatchArm>,
    },
    Provide {
        layer: String,
        body: Box<Expr>,
    },
    Assert {
        cond: Box<Expr>,
        rest: Box<Expr>,
    },
    Refl,
    Hole(String),
    Try(Box<Expr>),
    Rewrite {
        eq_proof: Box<Expr>,
        body: Box<Expr>,
    },
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Decl {
    Struct {
        name: String,
        export: bool,
        secret: bool,
        type_params: Vec<String>,
        fields: Vec<(String, TypeExpr)>,
    },
    Enum {
        name: String,
        export: bool,
        type_params: Vec<String>,
        variants: Vec<VariantDef>,
    },
    Error {
        name: String,
        root_kind: String,
        fields: Vec<(String, TypeExpr)>,
    },
    Effect {
        name: String,
        methods: Vec<MethodSig>,
    },
    Layer {
        name: String,
        effect: String,
        is_extern: bool,
        methods: Vec<MethodImpl>,
    },
    Fn {
        name: String,
        export: bool,
        type_params: Vec<String>,
        budget: Option<u64>,
        params: Vec<Param>,
        ret: TypeExpr,
        effects: Vec<String>,
        body: Expr,
    },
    Law {
        name: String,
        params: Vec<Param>,
        lhs: Expr,
        rhs: Expr,
    },
    Proof {
        name: String,
        params: Vec<Param>,
        body: Expr,
    },
    HostTest {
        name: String,
        params: Vec<Param>,
        body: Expr,
    },
}

impl Decl {
    pub fn kind_str(&self) -> &'static str {
        match self {
            Decl::Struct { .. } => "struct",
            Decl::Enum { .. } => "enum",
            Decl::Error { .. } => "error",
            Decl::Effect { .. } => "effect",
            Decl::Layer { .. } => "layer",
            Decl::Fn { .. } => "fn",
            Decl::Law { .. } => "law",
            Decl::Proof { .. } => "proof",
            Decl::HostTest { .. } => "host_test",
        }
    }

    pub fn leaf_name(&self) -> &str {
        match self {
            Decl::Struct { name, .. }
            | Decl::Enum { name, .. }
            | Decl::Error { name, .. }
            | Decl::Effect { name, .. }
            | Decl::Layer { name, .. }
            | Decl::Fn { name, .. }
            | Decl::Law { name, .. }
            | Decl::Proof { name, .. }
            | Decl::HostTest { name, .. } => name,
        }
    }

    pub fn effects(&self) -> Vec<String> {
        match self {
            Decl::Fn { effects, .. } => effects.clone(),
            _ => Vec::new(),
        }
    }

    pub fn type_sig(&self) -> String {
        match self {
            Decl::Struct { name, fields, .. } => {
                let fs: Vec<String> = fields.iter().map(|(f, t)| format!("{}:{}", f, fmt_type(t))).collect();
                format!("struct {} {{{}}}", name, fs.join(","))
            }
            Decl::Enum { name, variants, .. } => {
                let vs: Vec<String> = variants.iter().map(|v| v.name.clone()).collect();
                format!("enum {} [{}]", name, vs.join("|"))
            }
            Decl::Error { name, root_kind, .. } => format!("error {} : {}", name, root_kind),
            Decl::Effect { name, methods } => {
                let ms: Vec<String> = methods.iter().map(|m| m.name.clone()).collect();
                format!("effect {} [{}]", name, ms.join(","))
            }
            Decl::Layer { name, effect, .. } => format!("layer {} : {}", name, effect),
            Decl::Fn { params, ret, effects, .. } => {
                let ps: Vec<String> = params.iter().map(|p| fmt_type(&p.ty)).collect();
                let eff = if effects.is_empty() {
                    String::new()
                } else {
                    format!(" needs {{{}}}", effects.join(","))
                };
                format!("({}) -> {}{}", ps.join(","), fmt_type(ret), eff)
            }
            Decl::Law { params, .. } => {
                let ps: Vec<String> = params.iter().map(|p| fmt_type(&p.ty)).collect();
                format!("law ({}) -> Eq", ps.join(","))
            }
            Decl::Proof { params, .. } => {
                let ps: Vec<String> = params.iter().map(|p| fmt_type(&p.ty)).collect();
                format!("proof ({})", ps.join(","))
            }
            Decl::HostTest { params, .. } => {
                let ps: Vec<String> = params.iter().map(|p| fmt_type(&p.ty)).collect();
                format!("host_test ({})", ps.join(","))
            }
        }
    }

    pub fn ast_node_count(&self) -> usize {
        match self {
            Decl::Struct { fields, .. } => 1 + fields.len(),
            Decl::Enum { variants, .. } => 1 + variants.iter().map(|v| 1 + v.fields.len()).sum::<usize>(),
            Decl::Error { fields, .. } => 1 + fields.len(),
            Decl::Effect { methods, .. } => 1 + methods.len(),
            Decl::Layer { methods, .. } => 1 + methods.iter().map(|m| 1 + count_expr(&m.body)).sum::<usize>(),
            Decl::Fn { body, .. } | Decl::Proof { body, .. } | Decl::HostTest { body, .. } => 1 + count_expr(body),
            Decl::Law { lhs, rhs, .. } => 1 + count_expr(lhs) + count_expr(rhs),
        }
    }

    pub fn max_match_depth(&self) -> usize {
        match self {
            Decl::Fn { body, .. } | Decl::Proof { body, .. } | Decl::HostTest { body, .. } => match_depth_expr(body),
            Decl::Law { lhs, rhs, .. } => match_depth_expr(lhs).max(match_depth_expr(rhs)),
            Decl::Layer { methods, .. } => methods.iter().map(|m| match_depth_expr(&m.body)).max().unwrap_or(0),
            _ => 0,
        }
    }
}

fn count_expr(e: &Expr) -> usize {
    1 + match &e.kind {
        ExprKind::Var(_)
        | ExprKind::SelfRef
        | ExprKind::LitBool(_)
        | ExprKind::LitU64(_)
        | ExprKind::LitI64(_)
        | ExprKind::LitStr(_)
        | ExprKind::LitUnit
        | ExprKind::Refl
        | ExprKind::Hole(_) => 0,
        ExprKind::BinOp { lhs, rhs, .. } => count_expr(lhs) + count_expr(rhs),
        ExprKind::MethodCall { recv, args, .. } => count_expr(recv) + args.iter().map(count_expr).sum::<usize>(),
        ExprKind::Call { args, .. } => args.iter().map(count_expr).sum::<usize>(),
        ExprKind::Ctor { fields, .. } => fields.iter().map(|(_, v)| count_expr(v)).sum::<usize>(),
        ExprKind::FieldAccess { base, .. } => count_expr(base),
        ExprKind::Let { value, body, .. } => count_expr(value) + count_expr(body),
        ExprKind::Match { scrutinee, arms } => {
            count_expr(scrutinee) + arms.iter().map(|a| count_expr(&a.body)).sum::<usize>()
        }
        ExprKind::Provide { body, .. } => count_expr(body),
        ExprKind::Assert { cond, rest } => count_expr(cond) + count_expr(rest),
        ExprKind::Try(inner) => count_expr(inner),
        ExprKind::Rewrite { eq_proof, body } => count_expr(eq_proof) + count_expr(body),
    }
}

fn match_depth_expr(e: &Expr) -> usize {
    match &e.kind {
        ExprKind::Match { scrutinee, arms } => {
            let sub = arms.iter().map(|a| match_depth_expr(&a.body)).max().unwrap_or(0);
            (1 + sub).max(match_depth_expr(scrutinee))
        }
        ExprKind::BinOp { lhs, rhs, .. } => match_depth_expr(lhs).max(match_depth_expr(rhs)),
        ExprKind::MethodCall { recv, args, .. } => {
            match_depth_expr(recv).max(args.iter().map(match_depth_expr).max().unwrap_or(0))
        }
        ExprKind::Call { args, .. } => args.iter().map(match_depth_expr).max().unwrap_or(0),
        ExprKind::Ctor { fields, .. } => fields.iter().map(|(_, v)| match_depth_expr(v)).max().unwrap_or(0),
        ExprKind::FieldAccess { base, .. } | ExprKind::Try(base) | ExprKind::Provide { body: base, .. } => {
            match_depth_expr(base)
        }
        ExprKind::Rewrite { eq_proof, body } => match_depth_expr(eq_proof).max(match_depth_expr(body)),
        ExprKind::Let { value, body, .. } => match_depth_expr(value).max(match_depth_expr(body)),
        ExprKind::Assert { cond, rest } => match_depth_expr(cond).max(match_depth_expr(rest)),
        _ => 0,
    }
}

pub fn is_primitive_type(name: &str) -> bool {
    matches!(
        name,
        "Bool"
            | "Unit"
            | "U8"
            | "U32"
            | "U64"
            | "I64"
            | "Nat"
            | "F64"
            | "String"
            | "Bytes"
            | "Array"
            | "Map"
            | "Box"
            | "Option"
            | "Result"
            | "Tape"
    )
}

/// Collect external symbol references (excluding local variables, self-name, and primitives).
pub fn collect_external_refs(decl: &Decl, self_qualified: &str) -> BTreeSet<String> {
    let mut refs = BTreeSet::new();
    let self_leaf = decl.leaf_name();

    match decl {
        Decl::Struct { fields, .. } => {
            for (_, ty) in fields {
                collect_type_refs(ty, self_leaf, self_qualified, &mut refs);
            }
        }
        Decl::Enum { variants, .. } => {
            for v in variants {
                for (_, ty) in &v.fields {
                    collect_type_refs(ty, self_leaf, self_qualified, &mut refs);
                }
            }
        }
        Decl::Error { fields, .. } => {
            for (_, ty) in fields {
                collect_type_refs(ty, self_leaf, self_qualified, &mut refs);
            }
        }
        Decl::Effect { methods, .. } => {
            for m in methods {
                for p in &m.params {
                    collect_type_refs(&p.ty, self_leaf, self_qualified, &mut refs);
                }
                collect_type_refs(&m.ret, self_leaf, self_qualified, &mut refs);
            }
        }
        Decl::Layer { effect, methods, .. } => {
            refs.insert(effect.clone());
            for m in methods {
                let mut locals = BTreeSet::new();
                for p in &m.params {
                    collect_type_refs(&p.ty, self_leaf, self_qualified, &mut refs);
                    locals.insert(p.name.clone());
                }
                collect_type_refs(&m.ret, self_leaf, self_qualified, &mut refs);
                collect_expr_refs(&m.body, &locals, self_leaf, self_qualified, &mut refs);
            }
        }
        Decl::Fn { params, ret, effects, body, .. } => {
            let mut locals = BTreeSet::new();
            for e in effects {
                refs.insert(e.clone());
            }
            for p in params {
                collect_type_refs(&p.ty, self_leaf, self_qualified, &mut refs);
                locals.insert(p.name.clone());
            }
            collect_type_refs(ret, self_leaf, self_qualified, &mut refs);
            collect_expr_refs(body, &locals, self_leaf, self_qualified, &mut refs);
        }
        Decl::Law { params, lhs, rhs, .. } => {
            let mut locals = BTreeSet::new();
            for p in params {
                collect_type_refs(&p.ty, self_leaf, self_qualified, &mut refs);
                locals.insert(p.name.clone());
            }
            collect_expr_refs(lhs, &locals, self_leaf, self_qualified, &mut refs);
            collect_expr_refs(rhs, &locals, self_leaf, self_qualified, &mut refs);
        }
        Decl::Proof { params, body, .. } | Decl::HostTest { params, body, .. } => {
            let mut locals = BTreeSet::new();
            for p in params {
                collect_type_refs(&p.ty, self_leaf, self_qualified, &mut refs);
                locals.insert(p.name.clone());
            }
            collect_expr_refs(body, &locals, self_leaf, self_qualified, &mut refs);
        }
    }
    refs
}

fn collect_type_refs(ty: &TypeExpr, self_leaf: &str, self_qual: &str, out: &mut BTreeSet<String>) {
    match ty {
        TypeExpr::Named { name, args } => {
            if !is_primitive_type(name)
                && !CANONICAL_ROOT_ERRORS.contains(&name.as_str())
                && name != self_leaf
                && name != self_qual
            {
                out.insert(name.clone());
            }
            for a in args {
                collect_type_refs(a, self_leaf, self_qual, out);
            }
        }
        TypeExpr::ErrorUnion(items) => {
            for item in items {
                collect_type_refs(item, self_leaf, self_qual, out);
            }
        }
    }
}

fn collect_expr_refs(
    expr: &Expr,
    locals: &BTreeSet<String>,
    self_leaf: &str,
    self_qual: &str,
    out: &mut BTreeSet<String>,
) {
    match &expr.kind {
        ExprKind::Var(name) => {
            if !locals.contains(name) && name != self_leaf && name != self_qual {
                out.insert(name.clone());
            }
        }
        ExprKind::SelfRef
        | ExprKind::LitBool(_)
        | ExprKind::LitU64(_)
        | ExprKind::LitI64(_)
        | ExprKind::LitStr(_)
        | ExprKind::LitUnit
        | ExprKind::Refl
        | ExprKind::Hole(_) => {}
        ExprKind::BinOp { lhs, rhs, .. } => {
            collect_expr_refs(lhs, locals, self_leaf, self_qual, out);
            collect_expr_refs(rhs, locals, self_leaf, self_qual, out);
        }
        ExprKind::MethodCall { recv, args, .. } => {
            collect_expr_refs(recv, locals, self_leaf, self_qual, out);
            for a in args {
                collect_expr_refs(a, locals, self_leaf, self_qual, out);
            }
        }
        ExprKind::Call { callee, args } => {
            if !locals.contains(callee) && callee != self_leaf && callee != self_qual {
                out.insert(callee.clone());
            }
            for a in args {
                collect_expr_refs(a, locals, self_leaf, self_qual, out);
            }
        }
        ExprKind::Ctor { ty, fields, .. } => {
            if !is_primitive_type(ty) && ty != self_leaf && ty != self_qual {
                out.insert(ty.clone());
            }
            for (_, v) in fields {
                collect_expr_refs(v, locals, self_leaf, self_qual, out);
            }
        }
        ExprKind::FieldAccess { base, .. } => collect_expr_refs(base, locals, self_leaf, self_qual, out),
        ExprKind::Let { name, value, body, .. } => {
            collect_expr_refs(value, locals, self_leaf, self_qual, out);
            let mut next = locals.clone();
            next.insert(name.clone());
            collect_expr_refs(body, &next, self_leaf, self_qual, out);
        }
        ExprKind::Match { scrutinee, arms } => {
            collect_expr_refs(scrutinee, locals, self_leaf, self_qual, out);
            for arm in arms {
                let mut next = locals.clone();
                match &arm.pat {
                    Pattern::Var(v) => {
                        next.insert(v.clone());
                    }
                    Pattern::Ctor { ty, fields, .. } => {
                        if !is_primitive_type(ty) && ty != self_leaf && ty != self_qual {
                            out.insert(ty.clone());
                        }
                        for (_, bind) in fields {
                            if bind != "_" {
                                next.insert(bind.clone());
                            }
                        }
                    }
                    _ => {}
                }
                collect_expr_refs(&arm.body, &next, self_leaf, self_qual, out);
            }
        }
        ExprKind::Provide { layer, body } => {
            out.insert(layer.clone());
            collect_expr_refs(body, locals, self_leaf, self_qual, out);
        }
        ExprKind::Assert { cond, rest } => {
            collect_expr_refs(cond, locals, self_leaf, self_qual, out);
            collect_expr_refs(rest, locals, self_leaf, self_qual, out);
        }
        ExprKind::Try(inner) => collect_expr_refs(inner, locals, self_leaf, self_qual, out),
        ExprKind::Rewrite { eq_proof, body } => {
            collect_expr_refs(eq_proof, locals, self_leaf, self_qual, out);
            collect_expr_refs(body, locals, self_leaf, self_qual, out);
        }
    }
}

// ---------- Normative Canonical Binary Codec (Codec v1) ----------

const CODEC_VERSION: u8 = 2;

fn write_uleb128(buf: &mut Vec<u8>, mut val: u64) {
    loop {
        let mut byte = (val & 0x7f) as u8;
        val >>= 7;
        if val != 0 {
            byte |= 0x80;
        }
        buf.push(byte);
        if val == 0 {
            break;
        }
    }
}

fn write_str(buf: &mut Vec<u8>, s: &str) {
    write_uleb128(buf, s.len() as u64);
    buf.extend_from_slice(s.as_bytes());
}

fn write_ref(buf: &mut Vec<u8>, name: &str, resolved: &BTreeMap<String, Vec<u8>>) {
    if let Some(hash) = resolved.get(name) {
        buf.push(0x01); // resolved hash
        buf.extend_from_slice(hash);
    } else {
        buf.push(0x00); // primitive / built-in name
        write_str(buf, name);
    }
}

fn encode_type(buf: &mut Vec<u8>, ty: &TypeExpr, self_leaf: &str, resolved: &BTreeMap<String, Vec<u8>>) {
    match ty {
        TypeExpr::Named { name, args } => {
            buf.push(0x10);
            if name == self_leaf {
                buf.push(0x02); // SelfRef type
            } else {
                write_ref(buf, name, resolved);
            }
            write_uleb128(buf, args.len() as u64);
            for a in args {
                encode_type(buf, a, self_leaf, resolved);
            }
        }
        TypeExpr::ErrorUnion(items) => {
            buf.push(0x11);
            // Sort error union members by their canonical encoded bytes (rename-invariant!)
            let mut encoded: Vec<Vec<u8>> = items
                .iter()
                .map(|it| {
                    let mut b = Vec::new();
                    encode_type(&mut b, it, self_leaf, resolved);
                    b
                })
                .collect();
            encoded.sort();
            encoded.dedup();
            write_uleb128(buf, encoded.len() as u64);
            for e in encoded {
                buf.extend_from_slice(&e);
            }
        }
    }
}

fn encode_expr(
    buf: &mut Vec<u8>,
    expr: &Expr,
    env: &[String],
    self_leaf: &str,
    resolved: &BTreeMap<String, Vec<u8>>,
) {
    // Diagnostic node_id is intentionally excluded from canonical bytes!
    match &expr.kind {
        ExprKind::Var(name) => {
            if let Some(pos) = env.iter().rposition(|n| n == name) {
                let db_idx = (env.len() - 1 - pos) as u64;
                buf.push(0x20);
                write_uleb128(buf, db_idx);
            } else if name == self_leaf {
                buf.push(0x21); // SelfRef
            } else {
                buf.push(0x22); // External Ref
                write_ref(buf, name, resolved);
            }
        }
        ExprKind::SelfRef => buf.push(0x21),
        ExprKind::LitBool(b) => {
            buf.push(0x23);
            buf.push(if *b { 1 } else { 0 });
        }
        ExprKind::LitU64(n) => {
            buf.push(0x24);
            write_uleb128(buf, *n);
        }
        ExprKind::LitI64(n) => {
            buf.push(0x25);
            buf.extend_from_slice(&n.to_le_bytes());
        }
        ExprKind::LitStr(s) => {
            buf.push(0x26);
            write_str(buf, s);
        }
        ExprKind::LitUnit => buf.push(0x27),
        ExprKind::BinOp { op, lhs, rhs } => {
            buf.push(0x28);
            buf.push(*op as u8);
            encode_expr(buf, lhs, env, self_leaf, resolved);
            encode_expr(buf, rhs, env, self_leaf, resolved);
        }
        ExprKind::MethodCall { recv, method, args } => {
            buf.push(0x29);
            write_str(buf, method);
            encode_expr(buf, recv, env, self_leaf, resolved);
            write_uleb128(buf, args.len() as u64);
            for a in args {
                encode_expr(buf, a, env, self_leaf, resolved);
            }
        }
        ExprKind::Call { callee, args } => {
            buf.push(0x2a);
            if callee == self_leaf {
                buf.push(0x02); // SelfRef call
            } else {
                write_ref(buf, callee, resolved);
            }
            write_uleb128(buf, args.len() as u64);
            for a in args {
                encode_expr(buf, a, env, self_leaf, resolved);
            }
        }
        ExprKind::Ctor { ty, variant, fields } => {
            buf.push(0x2b);
            write_ref(buf, ty, resolved);
            write_str(buf, variant.as_deref().unwrap_or(""));
            let mut sorted_fields: Vec<&(String, Expr)> = fields.iter().collect();
            sorted_fields.sort_by(|a, b| a.0.cmp(&b.0));
            write_uleb128(buf, sorted_fields.len() as u64);
            for (fname, fexpr) in sorted_fields {
                write_str(buf, fname);
                encode_expr(buf, fexpr, env, self_leaf, resolved);
            }
        }
        ExprKind::FieldAccess { base, field } => {
            buf.push(0x2c);
            write_str(buf, field);
            encode_expr(buf, base, env, self_leaf, resolved);
        }
        ExprKind::Let { name, reusable, value, body } => {
            buf.push(0x2d);
            buf.push(if *reusable { 1 } else { 0 });
            encode_expr(buf, value, env, self_leaf, resolved);
            let mut next = env.to_vec();
            next.push(name.clone());
            encode_expr(buf, body, &next, self_leaf, resolved);
        }
        ExprKind::Match { scrutinee, arms } => {
            buf.push(0x2e);
            encode_expr(buf, scrutinee, env, self_leaf, resolved);
            write_uleb128(buf, arms.len() as u64);
            for arm in arms {
                let mut next = env.to_vec();
                match &arm.pat {
                    Pattern::Wildcard => buf.push(0x01),
                    Pattern::Var(v) => {
                        buf.push(0x02);
                        next.push(v.clone());
                    }
                    Pattern::LitBool(b) => {
                        buf.push(0x03);
                        buf.push(if *b { 1 } else { 0 });
                    }
                    Pattern::LitU64(n) => {
                        buf.push(0x04);
                        write_uleb128(buf, *n);
                    }
                    Pattern::Ctor { ty, variant, fields } => {
                        buf.push(0x05);
                        write_ref(buf, ty, resolved);
                        write_str(buf, variant.as_deref().unwrap_or(""));
                        let mut sorted: Vec<&(String, String)> = fields.iter().collect();
                        sorted.sort_by(|a, b| a.0.cmp(&b.0));
                        write_uleb128(buf, sorted.len() as u64);
                        for (fname, bind) in sorted {
                            write_str(buf, fname);
                            if bind == "_" {
                                buf.push(0x00);
                            } else {
                                buf.push(0x01);
                                next.push(bind.clone());
                            }
                        }
                    }
                }
                encode_expr(buf, &arm.body, &next, self_leaf, resolved);
            }
        }
        ExprKind::Refl => buf.push(0x2f),
        ExprKind::Hole(name) => {
            buf.push(0x30);
            write_str(buf, name);
        }
        ExprKind::Provide { layer, body } => {
            buf.push(0x32);
            write_ref(buf, layer, resolved);
            encode_expr(buf, body, env, self_leaf, resolved);
        }
        ExprKind::Assert { cond, rest } => {
            buf.push(0x33);
            encode_expr(buf, cond, env, self_leaf, resolved);
            encode_expr(buf, rest, env, self_leaf, resolved);
        }
        ExprKind::Try(inner) => {
            buf.push(0x31);
            encode_expr(buf, inner, env, self_leaf, resolved);
        }
        ExprKind::Rewrite { eq_proof, body } => {
            buf.push(0x34);
            encode_expr(buf, eq_proof, env, self_leaf, resolved);
            encode_expr(buf, body, env, self_leaf, resolved);
        }
    }
}

/// Produce deterministic canonical binary bytes + BLAKE3 hash (rename- and alpha-invariant!).
pub fn encode_canonical_decl(decl: &Decl, resolved: &BTreeMap<String, Vec<u8>>) -> (Vec<u8>, Vec<u8>) {
    let mut buf = Vec::new();
    buf.push(CODEC_VERSION);
    let self_leaf = decl.leaf_name();

    match decl {
        Decl::Struct { export, secret, type_params, fields, .. } => {
            buf.push(0x01);
            buf.push(if *export { 1 } else { 0 });
            buf.push(if *secret { 1 } else { 0 });
            write_uleb128(&mut buf, type_params.len() as u64);
            for tp in type_params {
                write_str(&mut buf, tp);
            }
            write_uleb128(&mut buf, fields.len() as u64);
            for (fname, fty) in fields {
                write_str(&mut buf, fname);
                encode_type(&mut buf, fty, self_leaf, resolved);
            }
        }
        Decl::Enum { export, type_params, variants, .. } => {
            buf.push(0x02);
            buf.push(if *export { 1 } else { 0 });
            write_uleb128(&mut buf, type_params.len() as u64);
            for tp in type_params {
                write_str(&mut buf, tp);
            }
            write_uleb128(&mut buf, variants.len() as u64);
            for v in variants {
                write_str(&mut buf, &v.name);
                write_uleb128(&mut buf, v.fields.len() as u64);
                for (fname, fty) in &v.fields {
                    write_str(&mut buf, fname);
                    encode_type(&mut buf, fty, self_leaf, resolved);
                }
            }
        }
        Decl::Error { root_kind, fields, .. } => {
            buf.push(0x03);
            write_str(&mut buf, root_kind);
            write_uleb128(&mut buf, fields.len() as u64);
            for (fname, fty) in fields {
                write_str(&mut buf, fname);
                encode_type(&mut buf, fty, self_leaf, resolved);
            }
        }
        Decl::Fn {
            export,
            type_params,
            budget,
            params,
            ret,
            effects,
            body,
            ..
        } => {
            buf.push(0x04);
            buf.push(if *export { 1 } else { 0 });
            write_uleb128(&mut buf, type_params.len() as u64);
            for tp in type_params {
                write_str(&mut buf, tp);
            }
            match budget {
                Some(b) => {
                    buf.push(1);
                    write_uleb128(&mut buf, *b);
                }
                None => buf.push(0),
            }
            // Sort effects by resolved hash (rename-invariant!)
            let mut eff_bytes: Vec<Vec<u8>> = effects
                .iter()
                .map(|e| {
                    let mut b = Vec::new();
                    write_ref(&mut b, e, resolved);
                    b
                })
                .collect();
            eff_bytes.sort();
            eff_bytes.dedup();
            write_uleb128(&mut buf, eff_bytes.len() as u64);
            for eb in eff_bytes {
                buf.extend_from_slice(&eb);
            }
            write_uleb128(&mut buf, params.len() as u64);
            let mut env = Vec::new();
            for p in params {
                buf.push(p.qty as u8);
                encode_type(&mut buf, &p.ty, self_leaf, resolved);
                env.push(p.name.clone());
            }
            encode_type(&mut buf, ret, self_leaf, resolved);
            encode_expr(&mut buf, body, &env, self_leaf, resolved);
        }
        Decl::Law { params, lhs, rhs, .. } => {
            buf.push(0x05);
            write_uleb128(&mut buf, params.len() as u64);
            let mut env = Vec::new();
            for p in params {
                buf.push(p.qty as u8);
                encode_type(&mut buf, &p.ty, self_leaf, resolved);
                env.push(p.name.clone());
            }
            encode_expr(&mut buf, lhs, &env, self_leaf, resolved);
            encode_expr(&mut buf, rhs, &env, self_leaf, resolved);
        }
        Decl::Proof { params, body, .. } => {
            buf.push(0x06);
            write_uleb128(&mut buf, params.len() as u64);
            let mut env = Vec::new();
            for p in params {
                buf.push(p.qty as u8);
                encode_type(&mut buf, &p.ty, self_leaf, resolved);
                env.push(p.name.clone());
            }
            encode_expr(&mut buf, body, &env, self_leaf, resolved);
        }
        Decl::Effect { methods, .. } => {
            buf.push(0x07);
            write_uleb128(&mut buf, methods.len() as u64);
            for m in methods {
                write_str(&mut buf, &m.name);
                write_uleb128(&mut buf, m.params.len() as u64);
                for p in &m.params {
                    encode_type(&mut buf, &p.ty, self_leaf, resolved);
                }
                encode_type(&mut buf, &m.ret, self_leaf, resolved);
            }
        }
        Decl::Layer { effect, is_extern, methods, .. } => {
            buf.push(0x08);
            buf.push(if *is_extern { 1 } else { 0 });
            write_ref(&mut buf, effect, resolved);
            write_uleb128(&mut buf, methods.len() as u64);
            for m in methods {
                write_str(&mut buf, &m.name);
                let mut env = Vec::new();
                write_uleb128(&mut buf, m.params.len() as u64);
                for p in &m.params {
                    encode_type(&mut buf, &p.ty, self_leaf, resolved);
                    env.push(p.name.clone());
                }
                encode_type(&mut buf, &m.ret, self_leaf, resolved);
                encode_expr(&mut buf, &m.body, &env, self_leaf, resolved);
            }
        }
        Decl::HostTest { params, body, .. } => {
            buf.push(0x09);
            write_uleb128(&mut buf, params.len() as u64);
            let mut env = Vec::new();
            for p in params {
                encode_type(&mut buf, &p.ty, self_leaf, resolved);
                env.push(p.name.clone());
            }
            encode_expr(&mut buf, body, &env, self_leaf, resolved);
        }
    }

    let hash = blake3::hash(&buf).as_bytes().to_vec();
    (buf, hash)
}

/// Validate semantic AST rules (canonical error root kind, no bare msg: String, quantified laws).
pub fn validate_decl_semantics(decl: &Decl) -> Result<(), DirtError> {
    match decl {
        Decl::Error { name, root_kind, fields } => {
            if !CANONICAL_ROOT_ERRORS.contains(&root_kind.as_str()) {
                return Err(DirtError::new(
                    "InvalidRootError",
                    format!("error '{}' references unknown root kind '{}'", name, root_kind),
                    Some(&format!("use one of: {}", CANONICAL_ROOT_ERRORS.join(", "))),
                ));
            }
            for (fname, fty) in fields {
                if matches!(fname.as_str(), "msg" | "message")
                    && matches!(fty, TypeExpr::Named { name: t, .. } if t == "String")
                {
                    return Err(DirtError::new(
                        "StringErrorForbidden",
                        format!("error '{}' cannot have free-form string field '{}'", name, fname),
                        Some("use typed structured fields instead of vague message strings"),
                    ));
                }
            }
        }
        Decl::Law { name, params, .. } => {
            if params.is_empty() {
                return Err(DirtError::new(
                    "ClosedLawForbidden",
                    format!("law '{}' has no quantified parameters (Axiom A2)", name),
                    Some("quantify over inputs, e.g. law done_is_terminal(event: JobEvent) -> { ... }"),
                ));
            }
        }
        _ => {}
    }
    Ok(())
}

// ---------- Canonical Pretty-Printer & AST Dump ----------

pub fn fmt_type(ty: &TypeExpr) -> String {
    match ty {
        TypeExpr::Named { name, args } => {
            if args.is_empty() {
                name.clone()
            } else {
                let inner: Vec<String> = args.iter().map(fmt_type).collect();
                format!("{}<{}>", name, inner.join(", "))
            }
        }
        TypeExpr::ErrorUnion(items) => {
            let mut parts: Vec<String> = items.iter().map(fmt_type).collect();
            parts.sort();
            parts.dedup();
            parts.join(" | ")
        }
    }
}

pub fn dump_ast_yaml(decl: &Decl) -> String {
    let mut out = String::new();
    out.push_str(&format!("kind: {}\n", decl.kind_str()));
    out.push_str(&format!("name: {}\n", decl.leaf_name()));
    out.push_str(&format!("nodes: {}\n", decl.ast_node_count()));
    match decl {
        Decl::Fn { body, .. } | Decl::Proof { body, .. } => {
            out.push_str("body:\n");
            dump_expr(&mut out, body, 1);
        }
        Decl::Law { lhs, rhs, .. } => {
            out.push_str("lhs:\n");
            dump_expr(&mut out, lhs, 1);
            out.push_str("rhs:\n");
            dump_expr(&mut out, rhs, 1);
        }
        _ => {
            out.push_str(&format!("sig: {}\n", decl.type_sig()));
        }
    }
    out
}

fn dump_expr(out: &mut String, e: &Expr, indent: usize) {
    let pad = "  ".repeat(indent);
    match &e.kind {
        ExprKind::Var(v) => out.push_str(&format!("{}#{} Var({})\n", pad, e.node_id, v)),
        ExprKind::SelfRef => out.push_str(&format!("{}#{} SelfRef\n", pad, e.node_id)),
        ExprKind::LitBool(b) => out.push_str(&format!("{}#{} Bool({})\n", pad, e.node_id, b)),
        ExprKind::LitU64(n) => out.push_str(&format!("{}#{} U64({})\n", pad, e.node_id, n)),
        ExprKind::LitI64(n) => out.push_str(&format!("{}#{} I64({})\n", pad, e.node_id, n)),
        ExprKind::LitStr(s) => out.push_str(&format!("{}#{} Str({:?})\n", pad, e.node_id, s)),
        ExprKind::LitUnit => out.push_str(&format!("{}#{} Unit\n", pad, e.node_id)),
        ExprKind::BinOp { op, lhs, rhs } => {
            out.push_str(&format!("{}#{} BinOp({:?})\n", pad, e.node_id, op));
            dump_expr(out, lhs, indent + 1);
            dump_expr(out, rhs, indent + 1);
        }
        ExprKind::MethodCall { recv, method, args } => {
            out.push_str(&format!("{}#{} Method({})\n", pad, e.node_id, method));
            dump_expr(out, recv, indent + 1);
            for a in args {
                dump_expr(out, a, indent + 1);
            }
        }
        ExprKind::Call { callee, args } => {
            out.push_str(&format!("{}#{} Call({})\n", pad, e.node_id, callee));
            for a in args {
                dump_expr(out, a, indent + 1);
            }
        }
        ExprKind::Ctor { ty, variant, fields } => {
            let v = variant.as_deref().unwrap_or("");
            out.push_str(&format!("{}#{} Ctor({}::{})\n", pad, e.node_id, ty, v));
            for (fname, fexpr) in fields {
                out.push_str(&format!("{}  {}:\n", pad, fname));
                dump_expr(out, fexpr, indent + 2);
            }
        }
        ExprKind::FieldAccess { base, field } => {
            out.push_str(&format!("{}#{} Field(.{})\n", pad, e.node_id, field));
            dump_expr(out, base, indent + 1);
        }
        ExprKind::Let { name, value, body, .. } => {
            out.push_str(&format!("{}#{} Let({})\n", pad, e.node_id, name));
            dump_expr(out, value, indent + 1);
            dump_expr(out, body, indent + 1);
        }
        ExprKind::Match { scrutinee, arms } => {
            out.push_str(&format!("{}#{} Match({} arms)\n", pad, e.node_id, arms.len()));
            dump_expr(out, scrutinee, indent + 1);
            for arm in arms {
                out.push_str(&format!("{}  arm {:?}:\n", pad, arm.pat));
                dump_expr(out, &arm.body, indent + 2);
            }
        }
        ExprKind::Refl => out.push_str(&format!("{}#{} Refl\n", pad, e.node_id)),
        ExprKind::Hole(h) => out.push_str(&format!("{}#{} Hole(?{})\n", pad, e.node_id, h)),
        ExprKind::Provide { layer, body } => {
            out.push_str(&format!("{}#{} Provide({})\n", pad, e.node_id, layer));
            dump_expr(out, body, indent + 1);
        }
        ExprKind::Assert { cond, rest } => {
            out.push_str(&format!("{}#{} Assert\n", pad, e.node_id));
            dump_expr(out, cond, indent + 1);
            dump_expr(out, rest, indent + 1);
        }
        ExprKind::Try(inner) => {
            out.push_str(&format!("{}#{} Try\n", pad, e.node_id));
            dump_expr(out, inner, indent + 1);
        }
        ExprKind::Rewrite { eq_proof, body } => {
            out.push_str(&format!("{}#{} Rewrite\n", pad, e.node_id));
            dump_expr(out, eq_proof, indent + 1);
            dump_expr(out, body, indent + 1);
        }
    }
}

pub fn dump_norm_yaml(decl: &Decl, resolved: &BTreeMap<String, Vec<u8>>, self_name: &str) -> String {
    let (bytes, hash) = encode_canonical_decl(decl, resolved);
    let mut out = String::new();
    out.push_str(&format!("kind: {}\n", decl.kind_str()));
    out.push_str(&format!("codec_ver: {}\n", CODEC_VERSION));
    out.push_str(&format!("hash: {}\n", crate::format::hex_encode(&hash)));
    out.push_str(&format!("canonical_bytes: {}\n", bytes.len()));
    let mut scope: Vec<String> = Vec::new();
    match decl {
        Decl::Fn { params, body, .. } | Decl::Proof { params, body, .. } => {
            for p in params {
                scope.push(p.name.clone());
            }
            out.push_str("norm:\n");
            dump_norm_expr(&mut out, body, &scope, resolved, self_name, 1);
        }
        Decl::Law { params, lhs, rhs, .. } => {
            for p in params {
                scope.push(p.name.clone());
            }
            out.push_str("lhs:\n");
            dump_norm_expr(&mut out, lhs, &scope, resolved, self_name, 1);
            out.push_str("rhs:\n");
            dump_norm_expr(&mut out, rhs, &scope, resolved, self_name, 1);
        }
        Decl::HostTest { params, body, .. } => {
            for p in params {
                scope.push(p.name.clone());
            }
            out.push_str("norm:\n");
            dump_norm_expr(&mut out, body, &scope, resolved, self_name, 1);
        }
        _ => {
            out.push_str(&format!("sig: {}\n", decl.type_sig()));
        }
    }
    out
}

fn dump_norm_expr(
    out: &mut String,
    e: &Expr,
    scope: &[String],
    resolved: &BTreeMap<String, Vec<u8>>,
    self_name: &str,
    indent: usize,
) {
    let pad = "  ".repeat(indent);
    match &e.kind {
        ExprKind::Var(v) => {
            if let Some(pos) = scope.iter().rposition(|s| s == v) {
                let db_idx = scope.len() - 1 - pos;
                out.push_str(&format!("{}Var(@{})\n", pad, db_idx));
            } else if v == self_name || self_name.ends_with(&format!(".{}", v)) {
                out.push_str(&format!("{}SelfRef\n", pad));
            } else if let Some(h) = resolved.get(v) {
                out.push_str(&format!("{}Ref({})\n", pad, &crate::format::hex_encode(h)[..12]));
            } else {
                out.push_str(&format!("{}Global({})\n", pad, v));
            }
        }
        ExprKind::SelfRef => out.push_str(&format!("{}SelfRef\n", pad)),
        ExprKind::LitBool(b) => out.push_str(&format!("{}Bool({})\n", pad, b)),
        ExprKind::LitU64(n) => out.push_str(&format!("{}U64({})\n", pad, n)),
        ExprKind::LitI64(n) => out.push_str(&format!("{}I64({})\n", pad, n)),
        ExprKind::LitStr(s) => out.push_str(&format!("{}Str({:?})\n", pad, s)),
        ExprKind::LitUnit => out.push_str(&format!("{}Unit\n", pad)),
        ExprKind::BinOp { op, lhs, rhs } => {
            out.push_str(&format!("{}BinOp({:?})\n", pad, op));
            dump_norm_expr(out, lhs, scope, resolved, self_name, indent + 1);
            dump_norm_expr(out, rhs, scope, resolved, self_name, indent + 1);
        }
        ExprKind::MethodCall { recv, method, args } => {
            out.push_str(&format!("{}Method({})\n", pad, method));
            dump_norm_expr(out, recv, scope, resolved, self_name, indent + 1);
            for a in args {
                dump_norm_expr(out, a, scope, resolved, self_name, indent + 1);
            }
        }
        ExprKind::Call { callee, args } => {
            let target = if callee == self_name || self_name.ends_with(&format!(".{}", callee)) {
                "SelfRef".to_string()
            } else if let Some(h) = resolved.get(callee) {
                format!("Ref({})", &crate::format::hex_encode(h)[..12])
            } else {
                callee.clone()
            };
            out.push_str(&format!("{}Call({})\n", pad, target));
            for a in args {
                dump_norm_expr(out, a, scope, resolved, self_name, indent + 1);
            }
        }
        ExprKind::Ctor { ty, variant, fields } => {
            let v = variant.as_deref().unwrap_or("");
            out.push_str(&format!("{}Ctor({}::{})\n", pad, ty, v));
            for (fname, fexpr) in fields {
                out.push_str(&format!("{}  {}:\n", pad, fname));
                dump_norm_expr(out, fexpr, scope, resolved, self_name, indent + 2);
            }
        }
        ExprKind::FieldAccess { base, field } => {
            out.push_str(&format!("{}Field(.{})\n", pad, field));
            dump_norm_expr(out, base, scope, resolved, self_name, indent + 1);
        }
        ExprKind::Let { name, value, body, .. } => {
            out.push_str(&format!("{}Let\n", pad));
            dump_norm_expr(out, value, scope, resolved, self_name, indent + 1);
            let mut inner = scope.to_vec();
            inner.push(name.clone());
            dump_norm_expr(out, body, &inner, resolved, self_name, indent + 1);
        }
        ExprKind::Match { scrutinee, arms } => {
            out.push_str(&format!("{}Match({} arms)\n", pad, arms.len()));
            dump_norm_expr(out, scrutinee, scope, resolved, self_name, indent + 1);
            for arm in arms {
                let mut inner = scope.to_vec();
                match &arm.pat {
                    Pattern::Ctor { fields, .. } => {
                        for (_, b) in fields {
                            inner.push(b.clone());
                        }
                    }
                    Pattern::Var(v) => inner.push(v.clone()),
                    _ => {}
                }
                out.push_str(&format!("{}  arm:\n", pad));
                dump_norm_expr(out, &arm.body, &inner, resolved, self_name, indent + 2);
            }
        }
        ExprKind::Refl => out.push_str(&format!("{}Refl\n", pad)),
        ExprKind::Hole(h) => out.push_str(&format!("{}Hole(?{})\n", pad, h)),
        ExprKind::Provide { layer, body } => {
            out.push_str(&format!("{}Provide({})\n", pad, layer));
            dump_norm_expr(out, body, scope, resolved, self_name, indent + 1);
        }
        ExprKind::Assert { cond, rest } => {
            out.push_str(&format!("{}Assert\n", pad));
            dump_norm_expr(out, cond, scope, resolved, self_name, indent + 1);
            dump_norm_expr(out, rest, scope, resolved, self_name, indent + 1);
        }
        ExprKind::Try(inner) => {
            out.push_str(&format!("{}Try\n", pad));
            dump_norm_expr(out, inner, scope, resolved, self_name, indent + 1);
        }
        ExprKind::Rewrite { eq_proof, body } => {
            out.push_str(&format!("{}Rewrite\n", pad));
            dump_norm_expr(out, eq_proof, scope, resolved, self_name, indent + 1);
            dump_norm_expr(out, body, scope, resolved, self_name, indent + 1);
        }
    }
}
