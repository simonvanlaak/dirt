use std::collections::{BTreeMap, HashMap};

use crate::ast::{BinOp, Expr, Pattern};
use crate::check::ModuleEnv;
use crate::core_ir::{
    CoreExpr, CoreExprKind, elaborate_expr, elaborate_fn, elaborate_layer_method,
};
use crate::validate::DirtError;

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Value {
    Unit,
    Bool(bool),
    U8(u8),
    U32(u32),
    U64(u64),
    I64(i64),
    Str(String),
    Bytes(Vec<u8>),
    Boxed(Box<Value>),
    Array(Vec<Value>),
    Map(BTreeMap<String, Value>),
    Tape(u64),
    Secret(Box<Value>),
    Ctor {
        ty: String,
        variant: Option<String>,
        fields: BTreeMap<String, Value>,
        secret: bool,
    },
    Ok(Box<Value>),
    Err {
        val: Box<Value>,
        trace: Vec<(String, u32)>,
    },
    Some(Box<Value>),
    None,
}

impl Value {
    pub fn is_secret(&self) -> bool {
        match self {
            Value::Secret(_) => true,
            Value::Ctor { secret, fields, .. } => *secret || fields.values().any(Value::is_secret),
            Value::Ok(v) | Value::Some(v) | Value::Boxed(v) => v.is_secret(),
            Value::Array(vs) => vs.iter().any(Value::is_secret),
            Value::Map(m) => m.values().any(Value::is_secret),
            Value::Err { val, .. } => val.is_secret(),
            _ => false,
        }
    }

    pub fn unwrap_secret(&self) -> &Value {
        match self {
            Value::Secret(inner) => inner.unwrap_secret(),
            other => other,
        }
    }

    pub fn encode_replay(&self) -> Result<String, DirtError> {
        if self.is_secret() {
            return Err(DirtError::new(
                "SecretRecordingForbidden",
                "cannot record @secret value into replay log",
                None,
            ));
        }
        match self {
            Value::Unit => Ok("unit:".into()),
            Value::Bool(b) => Ok(format!("bool:{}", b)),
            Value::U8(n) => Ok(format!("u8:{}", n)),
            Value::U32(n) => Ok(format!("u32:{}", n)),
            Value::U64(n) => Ok(format!("u64:{}", n)),
            Value::I64(n) => Ok(format!("i64:{}", n)),
            Value::Str(s) => Ok(format!("str:{}", crate::format::hex_encode(s.as_bytes()))),
            _ => Err(DirtError::new(
                "ReplayUnsupported",
                format!("replay encoding unsupported for value '{}'", self.display()),
                None,
            )),
        }
    }

    pub fn decode_replay(s: &str) -> Result<Value, DirtError> {
        let Some((tag, payload)) = s.split_once(':') else {
            return Err(DirtError::new("ReplayCorrupted", format!("malformed replay value '{}'", s), None));
        };
        match tag {
            "unit" => Ok(Value::Unit),
            "bool" => match payload {
                "true" => Ok(Value::Bool(true)),
                "false" => Ok(Value::Bool(false)),
                _ => Err(DirtError::new("ReplayCorrupted", "invalid bool in replay", None)),
            },
            "u8" => payload
                .parse::<u8>()
                .map(Value::U8)
                .map_err(|_| DirtError::new("ReplayCorrupted", "invalid u8 in replay", None)),
            "u32" => payload
                .parse::<u32>()
                .map(Value::U32)
                .map_err(|_| DirtError::new("ReplayCorrupted", "invalid u32 in replay", None)),
            "u64" => payload
                .parse::<u64>()
                .map(Value::U64)
                .map_err(|_| DirtError::new("ReplayCorrupted", "invalid u64 in replay", None)),
            "i64" => payload
                .parse::<i64>()
                .map(Value::I64)
                .map_err(|_| DirtError::new("ReplayCorrupted", "invalid i64 in replay", None)),
            "str" => {
                let mut bytes = Vec::with_capacity(payload.len() / 2);
                let raw = payload.as_bytes();
                if !raw.len().is_multiple_of(2) {
                    return Err(DirtError::new("ReplayCorrupted", "odd hex length in replay str", None));
                }
                for i in (0..raw.len()).step_by(2) {
                    let b = u8::from_str_radix(&payload[i..i + 2], 16)
                        .map_err(|_| DirtError::new("ReplayCorrupted", "invalid hex in replay str", None))?;
                    bytes.push(b);
                }
                let text = String::from_utf8(bytes)
                    .map_err(|_| DirtError::new("ReplayCorrupted", "invalid utf8 in replay str", None))?;
                Ok(Value::Str(text))
            }
            _ => Err(DirtError::new("ReplayCorrupted", format!("unknown replay value tag '{}'", tag), None)),
        }
    }

    pub fn display(&self) -> String {
        match self {
            Value::Unit => "()".into(),
            Value::Bool(b) => b.to_string(),
            Value::U8(n) => n.to_string(),
            Value::U32(n) => n.to_string(),
            Value::U64(n) => n.to_string(),
            Value::I64(n) => n.to_string(),
            Value::Str(s) => format!("{:?}", s),
            Value::Bytes(bs) => format!("Bytes({}B)", bs.len()),
            Value::Boxed(v) => format!("Box({})", v.display()),
            Value::Array(vs) => {
                let items: Vec<String> = vs.iter().map(Value::display).collect();
                format!("[{}]", items.join(", "))
            }
            Value::Map(m) => {
                let items: Vec<String> = m.iter().map(|(k, v)| format!("{:?}: {}", k, v.display())).collect();
                format!("{{{}}}", items.join(", "))
            }
            Value::Tape(seed) => format!("Tape(bt1_{:x})", seed),
            Value::Secret(_) => "<redacted>".into(),
            Value::Ctor { ty, variant, fields, secret } => {
                if *secret {
                    return format!("{} {{ <redacted> }}", ty);
                }
                let head = match variant {
                    Some(v) => format!("{}::{}", ty, v),
                    None => ty.clone(),
                };
                if fields.is_empty() {
                    head
                } else {
                    let fs: Vec<String> = fields.iter().map(|(k, v)| format!("{}: {}", k, v.display())).collect();
                    format!("{} {{ {} }}", head, fs.join(", "))
                }
            }
            Value::Ok(v) => format!("Result::Ok({})", v.display()),
            Value::Err { val, trace } => {
                if trace.is_empty() {
                    format!("Result::Err({})", val.display())
                } else {
                    let ts: Vec<String> = trace.iter().map(|(d, n)| format!("{}#{}", d, n)).collect();
                    format!("Result::Err({}) [trace: {}]", val.display(), ts.join(" -> "))
                }
            }
            Value::Some(v) => format!("Option::Some({})", v.display()),
            Value::None => "Option::None".into(),
        }
    }
}

#[derive(Debug, Clone)]
pub struct TraceStep {
    pub step: usize,
    pub def_name: String,
    pub node_id: u32,
    pub result: String,
}

pub struct EvalCtx {
    pub layers: HashMap<String, String>,
    pub trace: Vec<TraceStep>,
    pub record_trace: bool,
    pub tape_state: u64,
    pub steps: u64,
    pub step_budget: Option<u64>,
    pub recorded_effects: Vec<(String, Vec<String>, String)>,
    pub replay_effects: Option<std::collections::VecDeque<(String, Vec<String>, String)>>,
}

impl EvalCtx {
    pub fn new(record_trace: bool, seed: u64) -> Self {
        Self {
            layers: HashMap::new(),
            trace: Vec::new(),
            record_trace,
            tape_state: seed,
            steps: 0,
            step_budget: None,
            recorded_effects: Vec::new(),
            replay_effects: None,
        }
    }

    fn next_u64(&mut self) -> u64 {
        // SplitMix64 deterministic PRNG for Tape!
        self.tape_state = self.tape_state.wrapping_add(0x9e3779b97f4a7c15);
        let mut z = self.tape_state;
        z = (z ^ (z >> 30)).wrapping_mul(0xbf58476d1ce4e5b9);
        z = (z ^ (z >> 27)).wrapping_mul(0x94d049bb133111eb);
        z ^ (z >> 31)
    }
}

enum EvalFlow {
    Error(DirtError),
    EarlyReturn(Value),
}

impl From<DirtError> for EvalFlow {
    fn from(e: DirtError) -> Self {
        EvalFlow::Error(e)
    }
}

fn coerce_param_val(v: Value, ty: &crate::ast::TypeExpr) -> Value {
    let secret = v.is_secret();
    let base = v.unwrap_secret().clone();
    let coerced = match (base, ty) {
        (Value::U64(n), crate::ast::TypeExpr::Named { name, .. }) if name == "U8" => Value::U8(n as u8),
        (Value::U64(n), crate::ast::TypeExpr::Named { name, .. }) if name == "U32" => Value::U32(n as u32),
        (other, _) => other,
    };
    if secret {
        Value::Secret(Box::new(coerced))
    } else {
        coerced
    }
}

pub fn eval_fn_ctx(
    qual: &str,
    args: &[Value],
    env: &ModuleEnv,
    ctx: &mut EvalCtx,
) -> Result<Value, DirtError> {
    let fdecl = env
        .fns
        .get(qual)
        .ok_or_else(|| DirtError::new("UnknownFn", format!("fn '{}' not found", qual), None))?;
    let Some(core_fn) = elaborate_fn(qual, fdecl, env) else {
        return Err(DirtError::new("TypeError", format!("'{}' is not a fn", qual), None));
    };
    if core_fn.params.len() != args.len() {
        return Err(DirtError::new("ArityError", "argument count mismatch", None));
    }
    let ns = qual.rsplit_once('.').map(|(p, _)| p);
    let mut locals = HashMap::new();
    for ((pname, pty, _), v) in core_fn.params.iter().zip(args.iter()) {
        locals.insert(pname.clone(), coerce_param_val(v.clone(), pty));
    }
    // Cumulative budget accounting — NEVER reset steps across nested calls!
    let prev_budget = ctx.step_budget;
    if let Some(b) = core_fn.budget {
        let limit = ctx.steps.saturating_add(b);
        ctx.step_budget = Some(match prev_budget {
            Some(outer) => outer.min(limit),
            None => limit,
        });
    }
    // Catch EarlyReturn from `?` at the function boundary!
    let res = match eval_expr_inner(&core_fn.body, &locals, env, ns, qual, 0, ctx) {
        Ok(v) => v,
        Err(EvalFlow::EarlyReturn(v)) => v,
        Err(EvalFlow::Error(e)) => {
            ctx.step_budget = prev_budget;
            return Err(e);
        }
    };
    ctx.step_budget = prev_budget;
    if ctx.record_trace {
        let step = ctx.trace.len();
        ctx.trace.push(TraceStep {
            step,
            def_name: qual.to_string(),
            node_id: core_fn.body.node_id,
            result: res.display(),
        });
    }
    Ok(res)
}

pub fn eval_expr(
    expr: &Expr,
    locals: &HashMap<String, Value>,
    env: &ModuleEnv,
    ns: Option<&str>,
    cur_fn: &str,
    depth: usize,
) -> Result<Value, DirtError> {
    let mut ctx = EvalCtx::new(false, 0);
    eval_expr_ctx(expr, locals, env, ns, cur_fn, depth, &mut ctx)
}

pub fn eval_expr_ctx(
    expr: &Expr,
    locals: &HashMap<String, Value>,
    env: &ModuleEnv,
    ns: Option<&str>,
    cur_fn: &str,
    depth: usize,
    ctx: &mut EvalCtx,
) -> Result<Value, DirtError> {
    let var_types = HashMap::new();
    let core = elaborate_expr(expr, None, &var_types, env, ns);
    match eval_expr_inner(&core, locals, env, ns, cur_fn, depth, ctx) {
        Ok(v) => Ok(v),
        Err(EvalFlow::EarlyReturn(v)) => Ok(v),
        Err(EvalFlow::Error(e)) => Err(e),
    }
}

fn eval_expr_inner(
    expr: &CoreExpr,
    locals: &HashMap<String, Value>,
    env: &ModuleEnv,
    ns: Option<&str>,
    cur_fn: &str,
    depth: usize,
    ctx: &mut EvalCtx,
) -> Result<Value, EvalFlow> {
    if depth > 256 {
        return Err(DirtError::new("EvalLimit", "recursion depth limit exceeded", None).into());
    }
    ctx.steps += 1;
    if let Some(max_steps) = ctx.step_budget
        && ctx.steps > max_steps
    {
        return Err(DirtError::new(
            "BudgetExceeded",
            format!("function '{}' exceeded @budget({}) steps", cur_fn, max_steps),
            None,
        ).into());
    }
    match &expr.kind {
        CoreExprKind::Var(v) => locals
            .get(v)
            .cloned()
            .ok_or_else(|| DirtError::new("UnknownVar", format!("undefined var '{}'", v), None).into()),
        CoreExprKind::LitBool(b) => Ok(Value::Bool(*b)),
        CoreExprKind::LitU8(n) => Ok(Value::U8(*n)),
        CoreExprKind::LitU32(n) => Ok(Value::U32(*n)),
        CoreExprKind::LitU64(n) => Ok(Value::U64(*n)),
        CoreExprKind::LitI64(n) => Ok(Value::I64(*n)),
        CoreExprKind::LitF64(bits) => Ok(Value::U64(*bits)),
        CoreExprKind::LitStr(s) => Ok(Value::Str(s.clone())),
        CoreExprKind::LitUnit | CoreExprKind::Refl => Ok(Value::Unit),
        CoreExprKind::Provide { resolved_layer, resolved_effect, body } => {
            if !env.layers.contains_key(resolved_layer) {
                return Err(DirtError::new("UnknownLayer", format!("unknown layer '{}'", resolved_layer), None).into());
            }
            let prev = ctx.layers.insert(resolved_effect.clone(), resolved_layer.clone());
            let res = eval_expr_inner(body, locals, env, ns, cur_fn, depth + 1, ctx);
            match prev {
                Some(old) => { ctx.layers.insert(resolved_effect.clone(), old); }
                None => { ctx.layers.remove(resolved_effect); }
            }
            res
        }
        CoreExprKind::Assert { cond, rest } => {
            let cv = eval_expr_inner(cond, locals, env, ns, cur_fn, depth + 1, ctx)?;
            if *cv.unwrap_secret() != Value::Bool(true) {
                return Err(DirtError::new(
                    "AssertionFailed",
                    format!("assertion failed at {}#{}", cur_fn, expr.node_id),
                    None,
                ).into());
            }
            eval_expr_inner(rest, locals, env, ns, cur_fn, depth + 1, ctx)
        }
        CoreExprKind::BinOp { op, lhs, rhs } => {
            let l = eval_expr_inner(lhs, locals, env, ns, cur_fn, depth + 1, ctx)?;
            let r = eval_expr_inner(rhs, locals, env, ns, cur_fn, depth + 1, ctx)?;
            let tainted = l.is_secret() || r.is_secret();
            let lu = l.unwrap_secret();
            let ru = r.unwrap_secret();
            let res = match (op, lu, ru) {
                (BinOp::Eq, a, b) => Value::Bool(sem_eq(a, b)),
                (BinOp::Ne, a, b) => Value::Bool(!sem_eq(a, b)),
                (BinOp::Lt, a, b) => Value::Bool(uint_val(a)? < uint_val(b)?),
                (BinOp::Le, a, b) => Value::Bool(uint_val(a)? <= uint_val(b)?),
                (BinOp::Gt, a, b) => Value::Bool(uint_val(a)? > uint_val(b)?),
                (BinOp::Ge, a, b) => Value::Bool(uint_val(a)? >= uint_val(b)?),
                (BinOp::And, Value::Bool(a), Value::Bool(b)) => Value::Bool(*a && *b),
                (BinOp::Or, Value::Bool(a), Value::Bool(b)) => Value::Bool(*a || *b),
                (BinOp::Add, a, b) => Value::U64(uint_val(a)? + uint_val(b)?),
                _ => return Err(DirtError::new("EvalError", "invalid binary operands", None).into()),
            };
            Ok(if tainted { Value::Secret(Box::new(res)) } else { res })
        }
        CoreExprKind::MethodCall { recv, method, args } => {
            let rv = eval_expr_inner(recv, locals, env, ns, cur_fn, depth + 1, ctx)?;
            if matches!(rv.unwrap_secret(), Value::Tape(_)) {
                return match method.as_str() {
                    "draw_u32" => Ok(Value::U32(ctx.next_u64() as u32)),
                    "pick" => {
                        let bound = match eval_expr_inner(&args[0], locals, env, ns, cur_fn, depth + 1, ctx)?.unwrap_secret() {
                            Value::U64(n) if *n > 0 => *n,
                            Value::U32(n) if *n > 0 => *n as u64,
                            _ => 1,
                        };
                        Ok(Value::U64(ctx.next_u64() % bound))
                    }
                    "draw_bool" => Ok(Value::Bool((ctx.next_u64() & 1) == 1)),
                    _ => Err(DirtError::new("EvalError", format!("unknown Tape method '{}'", method), None).into()),
                };
            }
            // Stage 1.2: 0-arg methods on Box, Array, Map, Bytes, String
            match (method.as_str(), rv.unwrap_secret()) {
                ("unbox", Value::Boxed(inner)) => return Ok((**inner).clone()),
                ("len", Value::Array(v)) => return Ok(Value::U64(v.len() as u64)),
                ("len", Value::Map(m)) => return Ok(Value::U64(m.len() as u64)),
                ("len", Value::Bytes(b)) => return Ok(Value::U64(b.len() as u64)),
                ("len", Value::Str(s)) => return Ok(Value::U64(s.chars().count() as u64)),
                ("to_bytes", Value::Str(s)) => {
                    let out = Value::Bytes(s.as_bytes().to_vec());
                    return Ok(if rv.is_secret() { Value::Secret(Box::new(out)) } else { out });
                }
                ("strip_quoted", Value::Str(s)) => {
                    let out = Value::Str(strip_quoted_str(s));
                    return Ok(if rv.is_secret() { Value::Secret(Box::new(out)) } else { out });
                }
                ("is_uint", Value::Str(s)) => {
                    let t = s.trim();
                    let ok = !t.is_empty() && t.bytes().all(|b| b.is_ascii_digit());
                    let out = Value::Bool(ok);
                    return Ok(if rv.is_secret() { Value::Secret(Box::new(out)) } else { out });
                }
                ("escape_c", Value::Str(s)) => {
                    let mut out = String::from("\"");
                    for ch in s.chars() {
                        match ch {
                            '\\' => out.push_str("\\\\"),
                            '"' => out.push_str("\\\""),
                            '\n' => out.push_str("\\n"),
                            '\t' => out.push_str("\\t"),
                            '\r' => out.push_str("\\r"),
                            c => out.push(c),
                        }
                    }
                    out.push('"');
                    let val = Value::Str(out);
                    return Ok(if rv.is_secret() { Value::Secret(Box::new(val)) } else { val });
                }
                ("to_str", Value::U8(n)) => {
                    let out = Value::Str(n.to_string());
                    return Ok(if rv.is_secret() { Value::Secret(Box::new(out)) } else { out });
                }
                ("to_str", Value::U32(n)) => {
                    let out = Value::Str(n.to_string());
                    return Ok(if rv.is_secret() { Value::Secret(Box::new(out)) } else { out });
                }
                ("to_str", Value::U64(n)) => {
                    let out = Value::Str(n.to_string());
                    return Ok(if rv.is_secret() { Value::Secret(Box::new(out)) } else { out });
                }
                _ => {}
            }
            let av = eval_expr_inner(&args[0], locals, env, ns, cur_fn, depth + 1, ctx)?;
            // Stage 1.2: Collection & String methods
            match (method.as_str(), rv.unwrap_secret()) {
                ("push", Value::Array(v)) => {
                    let mut next = v.clone();
                    next.push(av);
                    return Ok(Value::Array(next));
                }
                ("get", Value::Array(v)) => {
                    let idx = uint_val(&av)? as usize;
                    return Ok(match v.get(idx) {
                        Some(item) => Value::Some(Box::new(item.clone())),
                        None => Value::None,
                    });
                }
                ("get_u64", Value::Array(v)) => {
                    let idx = uint_val(&av)? as usize;
                    let item = v.get(idx);
                    let tainted = rv.is_secret() || av.is_secret() || item.is_some_and(Value::is_secret);
                    let out = Value::U64(item.and_then(|x| uint_val(x).ok()).unwrap_or(0));
                    return Ok(if tainted { Value::Secret(Box::new(out)) } else { out });
                }
                ("get_str", Value::Array(v)) => {
                    let idx = uint_val(&av)? as usize;
                    let item = v.get(idx);
                    let tainted = rv.is_secret() || av.is_secret() || item.is_some_and(Value::is_secret);
                    let s = match item.map(Value::unwrap_secret) {
                        Some(Value::Str(s)) => s.clone(),
                        _ => String::new(),
                    };
                    let out = Value::Str(s);
                    return Ok(if tainted { Value::Secret(Box::new(out)) } else { out });
                }
                ("get_u64", Value::Map(m)) => {
                    let k = match av.unwrap_secret() { Value::Str(s) => s.clone(), other => other.display() };
                    let item = m.get(&k);
                    let tainted = rv.is_secret() || av.is_secret() || item.is_some_and(Value::is_secret);
                    let out = Value::U64(item.and_then(|x| uint_val(x).ok()).unwrap_or(0));
                    return Ok(if tainted { Value::Secret(Box::new(out)) } else { out });
                }
                ("get_str", Value::Map(m)) => {
                    let k = match av.unwrap_secret() { Value::Str(s) => s.clone(), other => other.display() };
                    let item = m.get(&k);
                    let tainted = rv.is_secret() || av.is_secret() || item.is_some_and(Value::is_secret);
                    let s = match item.map(Value::unwrap_secret) {
                        Some(Value::Str(s)) => s.clone(),
                        _ => String::new(),
                    };
                    let out = Value::Str(s);
                    return Ok(if tainted { Value::Secret(Box::new(out)) } else { out });
                }
                ("byte_at", Value::Str(s)) => {
                    let idx = uint_val(&av)? as usize;
                    let b = s.as_bytes().get(idx).copied().unwrap_or(0) as u64;
                    let out = Value::U64(b);
                    return Ok(if rv.is_secret() || av.is_secret() { Value::Secret(Box::new(out)) } else { out });
                }
                ("set", Value::Array(v)) => {
                    let idx = uint_val(&av)? as usize;
                    let val2 = eval_expr_inner(&args[1], locals, env, ns, cur_fn, depth + 1, ctx)?;
                    let mut next = v.clone();
                    if idx < next.len() {
                        next[idx] = val2;
                    }
                    return Ok(Value::Array(next));
                }
                ("insert", Value::Map(m)) => {
                    let val2 = eval_expr_inner(&args[1], locals, env, ns, cur_fn, depth + 1, ctx)?;
                    let mut next = m.clone();
                    let k = match av.unwrap_secret() {
                        Value::Str(s) => s.clone(),
                        other => other.display(),
                    };
                    next.insert(k, val2);
                    return Ok(Value::Map(next));
                }
                ("get", Value::Map(m)) => {
                    let k = match av.unwrap_secret() {
                        Value::Str(s) => s.clone(),
                        other => other.display(),
                    };
                    return Ok(match m.get(&k) {
                        Some(v) => Value::Some(Box::new(v.clone())),
                        None => Value::None,
                    });
                }
                ("contains", Value::Map(m)) => {
                    let k = match av.unwrap_secret() {
                        Value::Str(s) => s.clone(),
                        other => other.display(),
                    };
                    return Ok(Value::Bool(m.contains_key(&k)));
                }
                ("concat", Value::Str(s)) => {
                    let Value::Str(other) = av.unwrap_secret() else {
                        return Err(DirtError::new("EvalError", "String.concat requires String", None).into());
                    };
                    let out = Value::Str(format!("{}{}", s, other));
                    return Ok(if rv.is_secret() || av.is_secret() { Value::Secret(Box::new(out)) } else { out });
                }
                ("slice", Value::Str(s)) => {
                    let start = uint_val(&av)? as usize;
                    let end_v = eval_expr_inner(&args[1], locals, env, ns, cur_fn, depth + 1, ctx)?;
                    let end = uint_val(&end_v)? as usize;
                    let out: String = s.chars().skip(start).take(end.saturating_sub(start)).collect();
                    let val = Value::Str(out);
                    return Ok(if rv.is_secret() { Value::Secret(Box::new(val)) } else { val });
                }
                ("contains", Value::Str(s)) => {
                    let Value::Str(sub) = av.unwrap_secret() else {
                        return Err(DirtError::new("EvalError", "String.contains requires String", None).into());
                    };
                    let val = Value::Bool(s.contains(sub.as_str()));
                    return Ok(if rv.is_secret() || av.is_secret() { Value::Secret(Box::new(val)) } else { val });
                }
                ("starts_with", Value::Str(s)) => {
                    let Value::Str(pre) = av.unwrap_secret() else {
                        return Err(DirtError::new("EvalError", "String.starts_with requires String", None).into());
                    };
                    let val = Value::Bool(s.starts_with(pre.as_str()));
                    return Ok(if rv.is_secret() || av.is_secret() { Value::Secret(Box::new(val)) } else { val });
                }
                ("extract_between", Value::Str(s)) => {
                    let Value::Str(start_d) = av.unwrap_secret() else {
                        return Err(DirtError::new("EvalError", "extract_between requires String", None).into());
                    };
                    let end_v = eval_expr_inner(&args[1], locals, env, ns, cur_fn, depth + 1, ctx)?;
                    let Value::Str(end_d) = end_v.unwrap_secret() else {
                        return Err(DirtError::new("EvalError", "extract_between requires String", None).into());
                    };
                    let res = extract_between_str(s, start_d, end_d);
                    let val = Value::Str(res);
                    return Ok(if rv.is_secret() { Value::Secret(Box::new(val)) } else { val });
                }
                ("char_at", Value::Str(s)) => {
                    let idx = uint_val(&av)? as usize;
                    return Ok(match s.chars().nth(idx) {
                        Some(ch) => Value::Some(Box::new(Value::Str(ch.to_string()))),
                        None => Value::None,
                    });
                }
                ("concat", Value::Bytes(b)) => {
                    let Value::Bytes(other) = av.unwrap_secret() else {
                        return Err(DirtError::new("EvalError", "Bytes.concat requires Bytes", None).into());
                    };
                    let mut next = b.clone();
                    next.extend_from_slice(other);
                    return Ok(Value::Bytes(next));
                }
                ("get", Value::Bytes(b)) => {
                    let idx = uint_val(&av)? as usize;
                    return Ok(match b.get(idx) {
                        Some(byte) => Value::Some(Box::new(Value::U8(*byte))),
                        None => Value::None,
                    });
                }
                _ => {}
            }
            let tainted = rv.is_secret() || av.is_secret();
            let res = match (method.as_str(), rv.unwrap_secret(), av.unwrap_secret()) {
                // P1 #10 & Stage 1.2: Concrete width-accurate arithmetic & bitwise for U8, U32, U64, I64!
                ("wrap_add", Value::U8(a), b) => Value::U8(a.wrapping_add(uint_val(b)? as u8)),
                ("wrap_sub", Value::U8(a), b) => Value::U8(a.wrapping_sub(uint_val(b)? as u8)),
                ("wrap_mul", Value::U8(a), b) => Value::U8(a.wrapping_mul(uint_val(b)? as u8)),
                ("sat_add", Value::U8(a), b) => Value::U8(a.saturating_add(uint_val(b)? as u8)),
                ("sat_sub", Value::U8(a), b) => Value::U8(a.saturating_sub(uint_val(b)? as u8)),
                ("sat_mul", Value::U8(a), b) => Value::U8(a.saturating_mul(uint_val(b)? as u8)),
                ("bit_and", Value::U8(a), b) => Value::U8(a & (uint_val(b)? as u8)),
                ("bit_or", Value::U8(a), b) => Value::U8(a | (uint_val(b)? as u8)),
                ("bit_xor", Value::U8(a), b) => Value::U8(a ^ (uint_val(b)? as u8)),
                ("shl", Value::U8(a), b) => Value::U8(a.wrapping_shl(uint_val(b)? as u32)),
                ("shr", Value::U8(a), b) => Value::U8(a.wrapping_shr(uint_val(b)? as u32)),
                ("checked_add", Value::U8(a), b) => a.checked_add(uint_val(b)? as u8).map_or(Value::None, |v| Value::Some(Box::new(Value::U8(v)))),
                ("checked_sub", Value::U8(a), b) => a.checked_sub(uint_val(b)? as u8).map_or(Value::None, |v| Value::Some(Box::new(Value::U8(v)))),
                ("checked_mul", Value::U8(a), b) => a.checked_mul(uint_val(b)? as u8).map_or(Value::None, |v| Value::Some(Box::new(Value::U8(v)))),
                ("checked_div", Value::U8(a), b) => a.checked_div(uint_val(b)? as u8).map_or(Value::None, |v| Value::Some(Box::new(Value::U8(v)))),
                ("checked_rem", Value::U8(a), b) => a.checked_rem(uint_val(b)? as u8).map_or(Value::None, |v| Value::Some(Box::new(Value::U8(v)))),

                ("wrap_add", Value::U32(a), b) => Value::U32(a.wrapping_add(uint_val(b)? as u32)),
                ("wrap_sub", Value::U32(a), b) => Value::U32(a.wrapping_sub(uint_val(b)? as u32)),
                ("wrap_mul", Value::U32(a), b) => Value::U32(a.wrapping_mul(uint_val(b)? as u32)),
                ("sat_add", Value::U32(a), b) => Value::U32(a.saturating_add(uint_val(b)? as u32)),
                ("sat_sub", Value::U32(a), b) => Value::U32(a.saturating_sub(uint_val(b)? as u32)),
                ("sat_mul", Value::U32(a), b) => Value::U32(a.saturating_mul(uint_val(b)? as u32)),
                ("bit_and", Value::U32(a), b) => Value::U32(a & (uint_val(b)? as u32)),
                ("bit_or", Value::U32(a), b) => Value::U32(a | (uint_val(b)? as u32)),
                ("bit_xor", Value::U32(a), b) => Value::U32(a ^ (uint_val(b)? as u32)),
                ("shl", Value::U32(a), b) => Value::U32(a.wrapping_shl(uint_val(b)? as u32)),
                ("shr", Value::U32(a), b) => Value::U32(a.wrapping_shr(uint_val(b)? as u32)),
                ("checked_add", Value::U32(a), b) => a.checked_add(uint_val(b)? as u32).map_or(Value::None, |v| Value::Some(Box::new(Value::U32(v)))),
                ("checked_sub", Value::U32(a), b) => a.checked_sub(uint_val(b)? as u32).map_or(Value::None, |v| Value::Some(Box::new(Value::U32(v)))),
                ("checked_mul", Value::U32(a), b) => a.checked_mul(uint_val(b)? as u32).map_or(Value::None, |v| Value::Some(Box::new(Value::U32(v)))),
                ("checked_div", Value::U32(a), b) => a.checked_div(uint_val(b)? as u32).map_or(Value::None, |v| Value::Some(Box::new(Value::U32(v)))),
                ("checked_rem", Value::U32(a), b) => a.checked_rem(uint_val(b)? as u32).map_or(Value::None, |v| Value::Some(Box::new(Value::U32(v)))),

                ("wrap_add", Value::U64(a), b) => Value::U64(a.wrapping_add(uint_val(b)?)),
                ("wrap_sub", Value::U64(a), b) => Value::U64(a.wrapping_sub(uint_val(b)?)),
                ("wrap_mul", Value::U64(a), b) => Value::U64(a.wrapping_mul(uint_val(b)?)),
                ("sat_add", Value::U64(a), b) => Value::U64(a.saturating_add(uint_val(b)?)),
                ("sat_sub", Value::U64(a), b) => Value::U64(a.saturating_sub(uint_val(b)?)),
                ("sat_mul", Value::U64(a), b) => Value::U64(a.saturating_mul(uint_val(b)?)),
                ("bit_and", Value::U64(a), b) => Value::U64(a & uint_val(b)?),
                ("bit_or", Value::U64(a), b) => Value::U64(a | uint_val(b)?),
                ("bit_xor", Value::U64(a), b) => Value::U64(a ^ uint_val(b)?),
                ("shl", Value::U64(a), b) => Value::U64(a.wrapping_shl(uint_val(b)? as u32)),
                ("shr", Value::U64(a), b) => Value::U64(a.wrapping_shr(uint_val(b)? as u32)),
                ("checked_add", Value::U64(a), b) => a.checked_add(uint_val(b)?).map_or(Value::None, |v| Value::Some(Box::new(Value::U64(v)))),
                ("checked_sub", Value::U64(a), b) => a.checked_sub(uint_val(b)?).map_or(Value::None, |v| Value::Some(Box::new(Value::U64(v)))),
                ("checked_mul", Value::U64(a), b) => a.checked_mul(uint_val(b)?).map_or(Value::None, |v| Value::Some(Box::new(Value::U64(v)))),
                ("checked_div", Value::U64(a), b) => a.checked_div(uint_val(b)?).map_or(Value::None, |v| Value::Some(Box::new(Value::U64(v)))),
                ("checked_rem", Value::U64(a), b) => a.checked_rem(uint_val(b)?).map_or(Value::None, |v| Value::Some(Box::new(Value::U64(v)))),

                ("wrap_add", Value::I64(a), Value::I64(b)) => Value::I64(a.wrapping_add(*b)),
                ("wrap_sub", Value::I64(a), Value::I64(b)) => Value::I64(a.wrapping_sub(*b)),
                ("wrap_mul", Value::I64(a), Value::I64(b)) => Value::I64(a.wrapping_mul(*b)),
                ("checked_add", Value::I64(a), Value::I64(b)) => a.checked_add(*b).map_or(Value::None, |v| Value::Some(Box::new(Value::I64(v)))),
                ("checked_sub", Value::I64(a), Value::I64(b)) => a.checked_sub(*b).map_or(Value::None, |v| Value::Some(Box::new(Value::I64(v)))),
                ("checked_div", Value::I64(a), Value::I64(b)) => a.checked_div(*b).map_or(Value::None, |v| Value::Some(Box::new(Value::I64(v)))),
                _ => return Err(DirtError::new("EvalError", format!("unsupported method '{}'", method), None).into()),
            };
            Ok(if tainted { Value::Secret(Box::new(res)) } else { res })
        }
        CoreExprKind::Call { resolved_callee, is_effect_op, args } => {
            let mut evaled = Vec::with_capacity(args.len());
            for a in args {
                evaled.push(eval_expr_inner(a, locals, env, ns, cur_fn, depth + 1, ctx)?);
            }
            if *is_effect_op
                && let Some((eq, method_name)) = resolved_callee.rsplit_once('.')
            {
                let qual_op = resolved_callee.clone();
                let arg_strs: Vec<String> = evaled.iter().map(|v| v.display()).collect();
                if let Some(ref mut replay_q) = ctx.replay_effects {
                    let Some((rec_op, rec_args, rec_val)) = replay_q.pop_front() else {
                        return Err(DirtError::new(
                            "ReplayDiverged",
                            format!("replay log exhausted before effect call '{}'", qual_op),
                            None,
                        ).into());
                    };
                    if rec_op != qual_op || rec_args != arg_strs {
                        return Err(DirtError::new(
                            "ReplayDiverged",
                            format!(
                                "replay mismatch: expected {}({:?}), got {}({:?})",
                                rec_op, rec_args, qual_op, arg_strs
                            ),
                            None,
                        ).into());
                    }
                    return Ok(Value::decode_replay(&rec_val)?);
                }
                let lq = ctx.layers.get(eq).cloned().ok_or_else(|| {
                    DirtError::new("MissingProvider", format!("no layer provided for effect '{}'", eq), None)
                })?;
                if env.extern_layers.contains(&lq) {
                    let res = eval_extern_layer_op(&lq, method_name, &evaled)?;
                    if evaled.iter().any(Value::is_secret) || res.is_secret() {
                        ctx.recorded_effects.push((qual_op, arg_strs, "SECRET".into()));
                    } else if let Ok(enc) = res.encode_replay() {
                        ctx.recorded_effects.push((qual_op, arg_strs, enc));
                    }
                    return Ok(res);
                }
                let (_, methods) = env.layers.get(&lq).unwrap();
                let imp = methods.iter().find(|m| m.name == method_name).unwrap();
                let core_m = elaborate_layer_method(&lq, imp, env);
                let l_ns = lq.rsplit_once('.').map(|(p, _)| p);
                let mut mlocals = HashMap::new();
                for ((pname, pty, _), v) in core_m.params.iter().zip(evaled.iter()) {
                    mlocals.insert(pname.clone(), coerce_param_val(v.clone(), pty));
                }
                let res = eval_expr_inner(&core_m.body, &mlocals, env, l_ns, &format!("{}.{}", lq, method_name), depth + 1, ctx)?;
                if evaled.iter().any(Value::is_secret) || res.is_secret() {
                    ctx.recorded_effects.push((qual_op, arg_strs, "SECRET".into()));
                } else if let Ok(enc) = res.encode_replay() {
                    ctx.recorded_effects.push((qual_op, arg_strs, enc));
                }
                return Ok(res);
            }
            eval_fn_ctx(resolved_callee, &evaled, env, ctx).map_err(EvalFlow::Error)
        }
        CoreExprKind::Ctor { resolved_ty: ty, variant, fields } => {
            if ty == "Result" {
                let v = variant.as_deref().unwrap_or("");
                let inner = eval_expr_inner(&fields[0].1, locals, env, ns, cur_fn, depth + 1, ctx)?;
                return if v == "Ok" {
                    Ok(Value::Ok(Box::new(inner)))
                } else {
                    Ok(Value::Err {
                        val: Box::new(inner),
                        trace: vec![(cur_fn.to_string(), expr.node_id)],
                    })
                };
            }
            if ty == "Box" && variant.as_deref() == Some("new") && fields.len() == 1 {
                let inner = eval_expr_inner(&fields[0].1, locals, env, ns, cur_fn, depth + 1, ctx)?;
                return Ok(Value::Boxed(Box::new(inner)));
            }
            if ty == "Array" && variant.as_deref() == Some("new") && fields.is_empty() {
                return Ok(Value::Array(Vec::new()));
            }
            if ty == "Map" && variant.as_deref() == Some("new") && fields.is_empty() {
                return Ok(Value::Map(BTreeMap::new()));
            }
            if ty == "Bytes" && variant.as_deref() == Some("from_str") && fields.len() == 1 {
                let inner = eval_expr_inner(&fields[0].1, locals, env, ns, cur_fn, depth + 1, ctx)?;
                let Value::Str(s) = inner.unwrap_secret() else {
                    return Err(DirtError::new("EvalError", "Bytes::from_str requires String", None).into());
                };
                return Ok(Value::Bytes(s.as_bytes().to_vec()));
            }
            if ty == "Option" {
                let v = variant.as_deref().unwrap_or("");
                return if v == "None" {
                    Ok(Value::None)
                } else {
                    let inner = eval_expr_inner(&fields[0].1, locals, env, ns, cur_fn, depth + 1, ctx)?;
                    Ok(Value::Some(Box::new(inner)))
                };
            }
            let secret = env.secret_structs.contains(ty);
            let mut map = BTreeMap::new();
            for (fname, fexpr) in fields {
                map.insert(fname.clone(), eval_expr_inner(fexpr, locals, env, ns, cur_fn, depth + 1, ctx)?);
            }
            Ok(Value::Ctor {
                ty: ty.clone(),
                variant: variant.clone(),
                fields: map,
                secret,
            })
        }
        CoreExprKind::FieldAccess { base, field } => {
            let bv = eval_expr_inner(base, locals, env, ns, cur_fn, depth + 1, ctx)?;
            let parent_secret = bv.is_secret();
            if let Value::Ctor { fields, .. } = bv.unwrap_secret()
                && let Some(v) = fields.get(field)
            {
                return if parent_secret && !v.is_secret() {
                    Ok(Value::Secret(Box::new(v.clone())))
                } else {
                    Ok(v.clone())
                };
            }
            Err(DirtError::new("EvalError", format!("missing field '.{}'", field), None).into())
        }
        CoreExprKind::Let { name, value, body, .. } => {
            let vv = eval_expr_inner(value, locals, env, ns, cur_fn, depth + 1, ctx)?;
            let mut next = locals.clone();
            next.insert(name.clone(), vv);
            eval_expr_inner(body, &next, env, ns, cur_fn, depth + 1, ctx)
        }
        CoreExprKind::Match { scrutinee, arms } => {
            let sv = eval_expr_inner(scrutinee, locals, env, ns, cur_fn, depth + 1, ctx)?;
            let tainted = sv.is_secret();
            for arm in arms {
                if let Some(binds) = match_pat(&arm.pat, sv.unwrap_secret(), env, ns) {
                    let mut next = locals.clone();
                    for (k, v) in binds {
                        let bound = if tainted && !v.is_secret() {
                            Value::Secret(Box::new(v))
                        } else {
                            v
                        };
                        next.insert(k, bound);
                    }
                    return eval_expr_inner(&arm.body, &next, env, ns, cur_fn, depth + 1, ctx);
                }
            }
            Err(DirtError::new("EvalError", "non-exhaustive match at runtime", None).into())
        }
        CoreExprKind::Try(inner) => {
            let iv = eval_expr_inner(inner, locals, env, ns, cur_fn, depth + 1, ctx)?;
            match iv {
                Value::Ok(v) => Ok(*v),
                Value::Err { val, mut trace } => {
                    trace.push((cur_fn.to_string(), expr.node_id));
                    Err(EvalFlow::EarlyReturn(Value::Err { val, trace }))
                }
                _ => Err(DirtError::new("EvalError", "'?' on non-Result", None).into()),
            }
        }
        CoreExprKind::Rewrite { body, .. } => {
            eval_expr_inner(body, locals, env, ns, cur_fn, depth + 1, ctx)
        }
        CoreExprKind::Hole(h) => Err(DirtError::new("EvalError", format!("cannot evaluate ?{}", h), None).into()),
    }
}

fn uint_val(v: &Value) -> Result<u64, DirtError> {
    match v.unwrap_secret() {
        Value::U8(n) => Ok(*n as u64),
        Value::U32(n) => Ok(*n as u64),
        Value::U64(n) => Ok(*n),
        _ => Err(DirtError::new("EvalError", "expected unsigned integer", None)),
    }
}

fn eval_extern_layer_op(layer_qual: &str, method: &str, args: &[Value]) -> Result<Value, DirtError> {
    let leaf = layer_qual.rsplit('.').next().unwrap_or(layer_qual);
    match (leaf, method) {
        ("RealClock", "now") => {
            let ms = std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .map(|d| d.as_millis() as u64)
                .unwrap_or(0);
            Ok(Value::U64(ms))
        }
        ("RealFs", "read_file") => {
            let Some(Value::Str(p)) = args.first().map(Value::unwrap_secret) else {
                return Err(DirtError::new("EvalError", "RealFs.read_file expects String path", None));
            };
            let s = std::fs::read_to_string(p).unwrap_or_default();
            Ok(Value::Str(s))
        }
        ("RealFs", "write_file") => {
            let (Some(Value::Str(p)), Some(Value::Str(c))) = (
                args.first().map(Value::unwrap_secret),
                args.get(1).map(Value::unwrap_secret),
            ) else {
                return Err(DirtError::new("EvalError", "RealFs.write_file expects (String, String)", None));
            };
            Ok(Value::Bool(std::fs::write(p, c).is_ok()))
        }
        ("RealEnv", "get") => {
            let Some(Value::Str(k)) = args.first().map(Value::unwrap_secret) else {
                return Err(DirtError::new("EvalError", "RealEnv.get expects String key", None));
            };
            Ok(match std::env::var(k) {
                Ok(v) => Value::Some(Box::new(Value::Str(v))),
                Err(_) => Value::None,
            })
        }
        ("RealProcess", "compile_c") => {
            // P0 #1: Typed argv spawning (NEVER invoke /bin/sh -c or system()!)
            let (Some(Value::Str(c_path)), Some(Value::Str(out_path))) = (
                args.first().map(Value::unwrap_secret),
                args.get(1).map(Value::unwrap_secret),
            ) else {
                return Err(DirtError::new("EvalError", "RealProcess.compile_c expects (String, String)", None));
            };
            let st = std::process::Command::new("clang")
                .args(["-O3", c_path.as_str(), "-o", out_path.as_str()])
                .status()
                .map(|s| s.code().unwrap_or(1) as i64)
                .unwrap_or(1);
            Ok(Value::I64(st))
        }
        ("RealProcess", "run_z3") => {
            let Some(Value::Str(smt_path)) = args.first().map(Value::unwrap_secret) else {
                return Err(DirtError::new("EvalError", "RealProcess.run_z3 expects (String)", None));
            };
            let out = std::process::Command::new("z3")
                .args(["-T:1", smt_path.as_str()])
                .output()
                .map(|o| {
                    String::from_utf8_lossy(&o.stdout)
                        .lines()
                        .next()
                        .unwrap_or("error")
                        .trim()
                        .to_string()
                })
                .unwrap_or_else(|_| "error".to_string());
            Ok(Value::Str(out))
        }
        ("RealSqlite", "exec") => {
            let (Some(Value::Str(db_path)), Some(Value::Str(sql))) = (
                args.first().map(Value::unwrap_secret),
                args.get(1).map(Value::unwrap_secret),
            ) else {
                return Err(DirtError::new("EvalError", "RealSqlite.exec expects (String, String, ...)", None));
            };
            let p1 = match args.get(2).map(Value::unwrap_secret) {
                Some(Value::Str(s)) => s.clone(),
                _ => String::new(),
            };
            let p2 = match args.get(3).map(Value::unwrap_secret) {
                Some(Value::Str(s)) => s.clone(),
                _ => String::new(),
            };
            let p3 = match args.get(4).map(Value::unwrap_secret) {
                Some(Value::Str(s)) => s.clone(),
                _ => String::new(),
            };
            let Ok(conn) = rusqlite::Connection::open(db_path) else {
                return Ok(Value::Str("ERROR:open".into()));
            };
            let Ok(mut stmt) = conn.prepare(sql) else {
                return Ok(Value::Str("ERROR:prepare".into()));
            };
            let pcount = stmt.parameter_count();
            let col_count = stmt.column_count();
            if col_count > 0 {
                let mut rows_out = Vec::new();
                let res = match pcount {
                    0 => stmt.query([]),
                    1 => stmt.query([&p1]),
                    2 => stmt.query([&p1, &p2]),
                    _ => stmt.query([&p1, &p2, &p3]),
                };
                match res {
                    Ok(mut rows) => {
                        while let Ok(Some(row)) = rows.next() {
                            let mut cols = Vec::new();
                            for c in 0..col_count {
                                let v: String = row.get(c).unwrap_or_default();
                                cols.push(v);
                            }
                            rows_out.push(cols.join("\t"));
                        }
                        if rows_out.is_empty() {
                            Ok(Value::Str("OK".into()))
                        } else {
                            Ok(Value::Str(rows_out.join("\n")))
                        }
                    }
                    Err(_) => Ok(Value::Str("ERROR:step".into())),
                }
            } else {
                let res = match pcount {
                    0 => stmt.execute([]),
                    1 => stmt.execute([&p1]),
                    2 => stmt.execute([&p1, &p2]),
                    _ => stmt.execute([&p1, &p2, &p3]),
                };
                match res {
                    Ok(_) => Ok(Value::Str("OK".into())),
                    Err(_) => Ok(Value::Str("ERROR:step".into())),
                }
            }
        }
        ("DeterministicTasks", "run_schedule") => {
            let seed = args.first().and_then(|v| uint_val(v).ok()).unwrap_or(0);
            let mut sched = crate::tasks::DeterministicScheduler::new(seed);
            sched.spawn("worker_a", 2);
            sched.spawn("worker_b", 2);
            let log = sched.run_nursery();
            let summary: String = log.into_iter().map(|(_, s)| s).collect::<Vec<_>>().join(",");
            Ok(Value::Str(summary))
        }
        _ => Err(DirtError::new(
            "UnknownExternOp",
            format!("no host binding for extern layer '{}.{}'", layer_qual, method),
            None,
        )),
    }
}

/// Semantic equality ignores runtime error traces (Axiom A7).
fn sem_eq(a: &Value, b: &Value) -> bool {
    let au = a.unwrap_secret();
    let bu = b.unwrap_secret();
    match (au, bu) {
        (Value::U8(x), Value::U64(y)) => (*x as u64) == *y,
        (Value::U64(x), Value::U8(y)) => *x == (*y as u64),
        (Value::U32(x), Value::U64(y)) => (*x as u64) == *y,
        (Value::U64(x), Value::U32(y)) => *x == (*y as u64),
        (Value::Err { val: va, .. }, Value::Err { val: vb, .. }) => sem_eq(va, vb),
        (Value::Ok(va), Value::Ok(vb)) => sem_eq(va, vb),
        (Value::Some(va), Value::Some(vb)) => sem_eq(va, vb),
        (
            Value::Ctor { ty: ta, variant: va, fields: fa, .. },
            Value::Ctor { ty: tb, variant: vb, fields: fb, .. },
        ) => {
            ta == tb
                && va == vb
                && fa.len() == fb.len()
                && fa.iter().all(|(k, v)| fb.get(k).is_some_and(|w| sem_eq(v, w)))
        }
        _ => au == bu,
    }
}

fn match_pat(
    pat: &Pattern,
    val: &Value,
    env: &ModuleEnv,
    ns: Option<&str>,
) -> Option<HashMap<String, Value>> {
    match (pat, val) {
        (Pattern::Wildcard, _) => Some(HashMap::new()),
        (Pattern::Var(v), val) => {
            let mut m = HashMap::new();
            m.insert(v.clone(), val.clone());
            Some(m)
        }
        (Pattern::LitBool(a), Value::Bool(b)) if a == b => Some(HashMap::new()),
        (Pattern::LitU64(a), Value::U64(b)) if a == b => Some(HashMap::new()),
        (Pattern::LitU64(a), Value::U32(b)) if *a == (*b as u64) => Some(HashMap::new()),
        (Pattern::LitU64(a), Value::U8(b)) if *a == (*b as u64) => Some(HashMap::new()),
        (Pattern::Ctor { ty, variant, fields }, Value::Ok(v)) if ty == "Result" && variant.as_deref() == Some("Ok") => {
            let mut m = HashMap::new();
            if let Some((_, bind)) = fields.first() && bind != "_" {
                m.insert(bind.clone(), (**v).clone());
            }
            Some(m)
        }
        (Pattern::Ctor { ty, variant, fields }, Value::Err { val: v, .. })
            if ty == "Result" && variant.as_deref() == Some("Err") =>
        {
            let mut m = HashMap::new();
            if let Some((_, bind)) = fields.first() && bind != "_" {
                m.insert(bind.clone(), (**v).clone());
            }
            Some(m)
        }
        (Pattern::Ctor { ty, variant, fields }, Value::Some(v))
            if ty == "Option" && variant.as_deref() == Some("Some") =>
        {
            let mut m = HashMap::new();
            if let Some((_, bind)) = fields.first() && bind != "_" {
                m.insert(bind.clone(), (**v).clone());
            }
            Some(m)
        }
        (Pattern::Ctor { ty, variant, .. }, Value::None)
            if ty == "Option" && variant.as_deref() == Some("None") =>
        {
            Some(HashMap::new())
        }
        (
            Pattern::Ctor { ty, variant, fields },
            Value::Ctor { ty: vty, variant: vvar, fields: vfields, .. },
        ) => {
            let q = env.resolve_name(ty, ns);
            if q == *vty && variant == vvar {
                let mut m = HashMap::new();
                for (fname, bind) in fields {
                    let fv = vfields.get(fname)?;
                    if bind != "_" {
                        m.insert(bind.clone(), fv.clone());
                    }
                }
                Some(m)
            } else {
                None
            }
        }
        _ => None,
    }
}

fn strip_quoted_str(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    let mut in_str = false;
    let mut escaped = false;
    for ch in s.chars() {
        if in_str {
            if escaped {
                escaped = false;
            } else if ch == '\\' {
                escaped = true;
            } else if ch == '"' {
                in_str = false;
                out.push('"');
            }
        } else if ch == '"' {
            in_str = true;
            out.push('"');
        } else {
            out.push(ch);
        }
    }
    out
}

fn extract_between_str(s: &str, start_d: &str, end_d: &str) -> String {
    if let Some(a) = s.find(start_d) {
        let rest = &s[a + start_d.len()..];
        if let Some(b) = rest.find(end_d) {
            return rest[..b].trim().to_string();
        }
    }
    String::new()
}
