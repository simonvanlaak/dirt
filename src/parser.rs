use crate::ast::{
    BinOp, Decl, Expr, ExprKind, MatchArm, MethodImpl, MethodSig, Param, Pattern, Qty, TypeExpr, VariantDef,
};
use crate::validate::{DirtError, is_pascal_case, is_snake_case, reject_comments};

#[derive(Debug, Clone, PartialEq, Eq)]
enum Tok {
    Ident(String),
    Int(u64),
    Str(String),
    LParen,
    RParen,
    LBrace,
    RBrace,
    LAngle,
    RAngle,
    Comma,
    Colon,
    ColonColon,
    Semi,
    Dot,
    Arrow,
    FatArrow,
    Eq,
    EqEq,
    BangEq,
    Le,
    Ge,
    AndAnd,
    OrOr,
    Pipe,
    Plus,
    Minus,
    Question,
    At,
    Eof,
}

fn lex(src: &str) -> Result<Vec<Tok>, DirtError> {
    reject_comments(src)?;
    let bytes = src.as_bytes();
    let mut i = 0;
    let mut out = Vec::new();

    while i < bytes.len() {
        let b = bytes[i];
        if b.is_ascii_whitespace() {
            i += 1;
            continue;
        }
        if b == b'"' {
            i += 1;
            let mut s = String::new();
            let rest = &src[i..];
            let mut chars = rest.char_indices().peekable();
            let mut closed = false;
            while let Some((offset, ch)) = chars.next() {
                if ch == '"' {
                    i += offset + 1;
                    closed = true;
                    break;
                }
                if ch == '\\' {
                    if let Some((_, esc)) = chars.next() {
                        match esc {
                            'n' => s.push('\n'),
                            't' => s.push('\t'),
                            '"' => s.push('"'),
                            '\\' => s.push('\\'),
                            other => {
                                s.push('\\');
                                s.push(other);
                            }
                        }
                    } else {
                        return Err(DirtError::new("SyntaxError", "unterminated escape in string literal", None));
                    }
                } else {
                    s.push(ch);
                }
            }
            if !closed {
                return Err(DirtError::new("SyntaxError", "unterminated string literal", None));
            }
            out.push(Tok::Str(s));
            continue;
        }
        if b.is_ascii_digit() {
            let start = i;
            while i < bytes.len() && bytes[i].is_ascii_digit() {
                i += 1;
            }
            let num: u64 = src[start..i]
                .parse()
                .map_err(|_| DirtError::new("SyntaxError", "integer literal overflow", None))?;
            out.push(Tok::Int(num));
            continue;
        }
        if b.is_ascii_alphabetic() || b == b'_' {
            let start = i;
            while i < bytes.len() && (bytes[i].is_ascii_alphanumeric() || bytes[i] == b'_') {
                i += 1;
            }
            out.push(Tok::Ident(src[start..i].to_string()));
            continue;
        }

        let two = if i + 1 < bytes.len() {
            Some((b, bytes[i + 1]))
        } else {
            None
        };
        match two {
            Some((b':', b':')) => { out.push(Tok::ColonColon); i += 2; continue; }
            Some((b'-', b'>')) => { out.push(Tok::Arrow); i += 2; continue; }
            Some((b'=', b'>')) => { out.push(Tok::FatArrow); i += 2; continue; }
            Some((b'=', b'=')) => { out.push(Tok::EqEq); i += 2; continue; }
            Some((b'!', b'=')) => { out.push(Tok::BangEq); i += 2; continue; }
            Some((b'<', b'=')) => { out.push(Tok::Le); i += 2; continue; }
            Some((b'>', b'=')) => { out.push(Tok::Ge); i += 2; continue; }
            Some((b'&', b'&')) => { out.push(Tok::AndAnd); i += 2; continue; }
            Some((b'|', b'|')) => { out.push(Tok::OrOr); i += 2; continue; }
            _ => {}
        }

        let tok = match b {
            b'(' => Tok::LParen,
            b')' => Tok::RParen,
            b'{' => Tok::LBrace,
            b'}' => Tok::RBrace,
            b'<' => Tok::LAngle,
            b'>' => Tok::RAngle,
            b',' => Tok::Comma,
            b':' => Tok::Colon,
            b';' => Tok::Semi,
            b'.' => Tok::Dot,
            b'=' => Tok::Eq,
            b'|' => Tok::Pipe,
            b'+' => Tok::Plus,
            b'-' => Tok::Minus,
            b'?' => Tok::Question,
            b'@' => Tok::At,
            other => {
                return Err(DirtError::new(
                    "SyntaxError",
                    format!("unexpected character '{}'", other as char),
                    None,
                ));
            }
        };
        out.push(tok);
        i += 1;
    }
    out.push(Tok::Eof);
    Ok(out)
}

struct Parser {
    toks: Vec<Tok>,
    pos: usize,
    next_id: u32,
}

impl Parser {
    fn new(toks: Vec<Tok>) -> Self {
        Self { toks, pos: 0, next_id: 1 }
    }

    fn alloc_id(&mut self) -> u32 {
        let id = self.next_id;
        self.next_id += 1;
        id
    }

    fn peek(&self) -> &Tok {
        self.toks.get(self.pos).unwrap_or(&Tok::Eof)
    }

    fn peek2(&self) -> &Tok {
        self.toks.get(self.pos + 1).unwrap_or(&Tok::Eof)
    }

    fn bump(&mut self) -> Tok {
        let t = self.peek().clone();
        if self.pos < self.toks.len() {
            self.pos += 1;
        }
        t
    }

    fn expect(&mut self, want: Tok) -> Result<(), DirtError> {
        let got = self.bump();
        if got == want {
            Ok(())
        } else {
            Err(DirtError::new(
                "SyntaxError",
                format!("expected {:?}, got {:?}", want, got),
                None,
            ))
        }
    }

    fn expect_ident(&mut self) -> Result<String, DirtError> {
        match self.bump() {
            Tok::Ident(s) => Ok(s),
            other => Err(DirtError::new(
                "SyntaxError",
                format!("expected identifier, got {:?}", other),
                None,
            )),
        }
    }

    fn expect_kw(&mut self, kw: &str) -> Result<(), DirtError> {
        let got = self.expect_ident()?;
        if got == kw {
            Ok(())
        } else {
            Err(DirtError::new(
                "SyntaxError",
                format!("expected keyword '{}', got '{}'", kw, got),
                None,
            ))
        }
    }

    fn parse_decl_item(&mut self) -> Result<Decl, DirtError> {
        let mut export = false;
        let mut secret = false;
        let mut budget: Option<u64> = None;
        while matches!(self.peek(), Tok::At) {
            self.bump();
            let attr = self.expect_ident()?;
            match attr.as_str() {
                "export" => export = true,
                "secret" => secret = true,
                "budget" => {
                    self.expect(Tok::LParen)?;
                    match self.bump() {
                        Tok::Int(n) => budget = Some(n),
                        other => {
                            return Err(DirtError::new(
                                "SyntaxError",
                                format!("expected integer step limit in @budget(...), got {:?}", other),
                                None,
                            ));
                        }
                    }
                    self.expect(Tok::RParen)?;
                }
                _ => {
                    return Err(DirtError::new(
                        "SyntaxError",
                        format!("unknown attribute '@{}'", attr),
                        Some("supported attributes: @export, @secret, @budget(N)"),
                    ));
                }
            }
        }

        let kw = self.expect_ident()?;
        match kw.as_str() {
            "struct" => self.parse_struct(export, secret),
            "enum" => self.parse_enum(export),
            "error" => self.parse_error(),
            "effect" => self.parse_effect(),
            "extern" => {
                self.expect_kw("layer")?;
                self.parse_layer(true)
            }
            "layer" => self.parse_layer(false),
            "fn" => self.parse_fn(export, budget),
            "law" => self.parse_law(),
            "proof" => self.parse_proof(),
            "host_test" => self.parse_host_test(),
            other => Err(DirtError::new(
                "SyntaxError",
                format!(
                    "expected declaration keyword (struct/enum/error/effect/layer/extern layer/fn/law/proof/host_test), got '{}'",
                    other
                ),
                None,
            )),
        }
    }

    fn parse_type_params(&mut self) -> Result<Vec<String>, DirtError> {
        let mut params = Vec::new();
        if matches!(self.peek(), Tok::LAngle) {
            self.bump();
            while !matches!(self.peek(), Tok::RAngle | Tok::Eof) {
                let tp = self.expect_ident()?;
                if !is_pascal_case(&tp) {
                    return Err(DirtError::new(
                        "InvalidCasing",
                        format!("type parameter '{}' must be PascalCase", tp),
                        None,
                    ));
                }
                params.push(tp);
                if matches!(self.peek(), Tok::Comma) {
                    self.bump();
                } else {
                    break;
                }
            }
            self.expect(Tok::RAngle)?;
        }
        Ok(params)
    }

    fn parse_decl(&mut self) -> Result<Decl, DirtError> {
        let decl = self.parse_decl_item()?;
        if !matches!(self.peek(), Tok::Eof) {
            return Err(DirtError::new(
                "SyntaxError",
                format!("unexpected trailing token {:?}", self.peek()),
                None,
            ));
        }
        Ok(decl)
    }

    fn parse_fields_braced(&mut self) -> Result<Vec<(String, TypeExpr)>, DirtError> {
        self.expect(Tok::LBrace)?;
        let mut fields = Vec::new();
        while !matches!(self.peek(), Tok::RBrace | Tok::Eof) {
            let fname = self.expect_ident()?;
            if !is_snake_case(&fname) {
                return Err(DirtError::new(
                    "InvalidCasing",
                    format!("field '{}' must be snake_case", fname),
                    None,
                ));
            }
            self.expect(Tok::Colon)?;
            let ty = self.parse_type()?;
            fields.push((fname, ty));
            if matches!(self.peek(), Tok::Comma) {
                self.bump();
            } else {
                break;
            }
        }
        self.expect(Tok::RBrace)?;
        Ok(fields)
    }

    fn parse_struct(&mut self, export: bool, secret: bool) -> Result<Decl, DirtError> {
        let name = self.expect_ident()?;
        if !is_pascal_case(&name) {
            return Err(DirtError::new("InvalidCasing", format!("struct '{}' must be PascalCase", name), None));
        }
        let type_params = self.parse_type_params()?;
        let fields = self.parse_fields_braced()?;
        Ok(Decl::Struct { name, export, secret, type_params, fields })
    }

    fn parse_enum(&mut self, export: bool) -> Result<Decl, DirtError> {
        let name = self.expect_ident()?;
        if !is_pascal_case(&name) {
            return Err(DirtError::new("InvalidCasing", format!("enum '{}' must be PascalCase", name), None));
        }
        let type_params = self.parse_type_params()?;
        self.expect(Tok::LBrace)?;
        let mut variants = Vec::new();
        while !matches!(self.peek(), Tok::RBrace | Tok::Eof) {
            let vname = self.expect_ident()?;
            if !is_pascal_case(&vname) {
                return Err(DirtError::new("InvalidCasing", format!("variant '{}' must be PascalCase", vname), None));
            }
            let fields = if matches!(self.peek(), Tok::LBrace) {
                self.parse_fields_braced()?
            } else {
                Vec::new()
            };
            variants.push(VariantDef { name: vname, fields });
            if matches!(self.peek(), Tok::Comma) {
                self.bump();
            } else {
                break;
            }
        }
        self.expect(Tok::RBrace)?;
        Ok(Decl::Enum { name, export, type_params, variants })
    }

    fn parse_error(&mut self) -> Result<Decl, DirtError> {
        let name = self.expect_ident()?;
        if !is_pascal_case(&name) {
            return Err(DirtError::new("InvalidCasing", format!("error '{}' must be PascalCase", name), None));
        }
        self.expect(Tok::Colon)?;
        let root_kind = self.expect_ident()?;
        let fields = if matches!(self.peek(), Tok::LBrace) {
            self.parse_fields_braced()?
        } else {
            Vec::new()
        };
        Ok(Decl::Error { name, root_kind, fields })
    }

    fn parse_params(&mut self) -> Result<Vec<Param>, DirtError> {
        self.expect(Tok::LParen)?;
        let mut params = Vec::new();
        while !matches!(self.peek(), Tok::RParen | Tok::Eof) {
            let qty = match self.peek() {
                Tok::Plus => { self.bump(); Qty::Reusable }
                Tok::Minus => { self.bump(); Qty::Erased }
                _ => Qty::Affine,
            };
            let pname = self.expect_ident()?;
            if !is_snake_case(&pname) && !pname.starts_with('_') {
                return Err(DirtError::new("InvalidCasing", format!("parameter '{}' must be snake_case", pname), None));
            }
            self.expect(Tok::Colon)?;
            let ty = self.parse_type()?;
            params.push(Param { qty, name: pname, ty });
            if matches!(self.peek(), Tok::Comma) {
                self.bump();
            } else {
                break;
            }
        }
        self.expect(Tok::RParen)?;
        Ok(params)
    }

    fn parse_fn(&mut self, export: bool, budget: Option<u64>) -> Result<Decl, DirtError> {
        let name = self.expect_ident()?;
        if !is_snake_case(&name) {
            return Err(DirtError::new("InvalidCasing", format!("fn '{}' must be snake_case", name), None));
        }
        let type_params = self.parse_type_params()?;
        let params = self.parse_params()?;
        self.expect(Tok::Arrow)?;
        let ret = self.parse_type()?;
        let mut effects = Vec::new();
        if matches!(self.peek(), Tok::Ident(s) if s == "needs") {
            self.bump();
            self.expect(Tok::LBrace)?;
            while !matches!(self.peek(), Tok::RBrace | Tok::Eof) {
                effects.push(self.expect_ident()?);
                if matches!(self.peek(), Tok::Comma) {
                    self.bump();
                } else {
                    break;
                }
            }
            self.expect(Tok::RBrace)?;
        }
        let body = self.parse_block()?;
        Ok(Decl::Fn { name, export, type_params, budget, params, ret, effects, body })
    }

    fn parse_law(&mut self) -> Result<Decl, DirtError> {
        let name = self.expect_ident()?;
        if !is_snake_case(&name) {
            return Err(DirtError::new("InvalidCasing", format!("law '{}' must be snake_case", name), None));
        }
        let params = self.parse_params()?;
        self.expect(Tok::Arrow)?;
        self.expect(Tok::LBrace)?;
        let eq_expr = self.parse_expr()?;
        self.expect(Tok::RBrace)?;
        match eq_expr.kind {
            ExprKind::BinOp { op: BinOp::Eq, lhs, rhs } => Ok(Decl::Law { name, params, lhs: *lhs, rhs: *rhs }),
            _ => Err(DirtError::new(
                "SyntaxError",
                "law body must be an equality `{ lhs == rhs }`",
                None,
            )),
        }
    }

    fn parse_proof(&mut self) -> Result<Decl, DirtError> {
        let name = self.expect_ident()?;
        if !is_snake_case(&name) {
            return Err(DirtError::new("InvalidCasing", format!("proof '{}' must be snake_case", name), None));
        }
        let params = self.parse_params()?;
        let body = self.parse_block()?;
        Ok(Decl::Proof { name, params, body })
    }

    fn parse_effect(&mut self) -> Result<Decl, DirtError> {
        let name = self.expect_ident()?;
        if !is_pascal_case(&name) {
            return Err(DirtError::new("InvalidCasing", format!("effect '{}' must be PascalCase", name), None));
        }
        self.expect(Tok::LBrace)?;
        let mut methods = Vec::new();
        while !matches!(self.peek(), Tok::RBrace | Tok::Eof) {
            self.expect_kw("fn")?;
            let mname = self.expect_ident()?;
            if !is_snake_case(&mname) {
                return Err(DirtError::new("InvalidCasing", format!("effect method '{}' must be snake_case", mname), None));
            }
            let params = self.parse_params()?;
            self.expect(Tok::Arrow)?;
            let ret = self.parse_type()?;
            self.expect(Tok::Semi)?;
            methods.push(MethodSig { name: mname, params, ret });
        }
        self.expect(Tok::RBrace)?;
        Ok(Decl::Effect { name, methods })
    }

    fn parse_layer(&mut self, is_extern: bool) -> Result<Decl, DirtError> {
        let name = self.expect_ident()?;
        if !is_pascal_case(&name) {
            return Err(DirtError::new("InvalidCasing", format!("layer '{}' must be PascalCase", name), None));
        }
        self.expect(Tok::Colon)?;
        let effect = self.expect_ident()?;
        if !is_pascal_case(&effect) {
            return Err(DirtError::new("InvalidCasing", format!("effect '{}' must be PascalCase", effect), None));
        }
        self.expect(Tok::LBrace)?;
        let mut methods = Vec::new();
        while !matches!(self.peek(), Tok::RBrace | Tok::Eof) {
            self.expect_kw("fn")?;
            let mname = self.expect_ident()?;
            if !is_snake_case(&mname) {
                return Err(DirtError::new("InvalidCasing", format!("layer method '{}' must be snake_case", mname), None));
            }
            let params = self.parse_params()?;
            self.expect(Tok::Arrow)?;
            let ret = self.parse_type()?;
            let body = if is_extern && matches!(self.peek(), Tok::Semi) {
                self.bump();
                Expr { node_id: self.alloc_id(), kind: ExprKind::LitUnit }
            } else {
                self.parse_block()?
            };
            methods.push(MethodImpl { name: mname, params, ret, body });
        }
        self.expect(Tok::RBrace)?;
        Ok(Decl::Layer { name, effect, is_extern, methods })
    }

    fn parse_host_test(&mut self) -> Result<Decl, DirtError> {
        let name = self.expect_ident()?;
        if !is_snake_case(&name) {
            return Err(DirtError::new("InvalidCasing", format!("host_test '{}' must be snake_case", name), None));
        }
        let params = self.parse_params()?;
        let body = self.parse_block()?;
        Ok(Decl::HostTest { name, params, body })
    }

    fn parse_type(&mut self) -> Result<TypeExpr, DirtError> {
        let first = self.parse_single_type()?;
        if !matches!(self.peek(), Tok::Pipe) {
            return Ok(first);
        }
        let mut items = vec![first];
        while matches!(self.peek(), Tok::Pipe) {
            self.bump();
            items.push(self.parse_single_type()?);
        }
        Ok(TypeExpr::ErrorUnion(items))
    }

    fn parse_single_type(&mut self) -> Result<TypeExpr, DirtError> {
        let mut name = self.expect_ident()?;
        while matches!(self.peek(), Tok::Dot) {
            self.bump();
            let seg = self.expect_ident()?;
            name.push('.');
            name.push_str(&seg);
        }
        let mut args = Vec::new();
        if matches!(self.peek(), Tok::LAngle) {
            self.bump();
            while !matches!(self.peek(), Tok::RAngle | Tok::Eof) {
                args.push(self.parse_type()?);
                if matches!(self.peek(), Tok::Comma) {
                    self.bump();
                } else {
                    break;
                }
            }
            self.expect(Tok::RAngle)?;
        }
        Ok(TypeExpr::Named { name, args })
    }

    fn parse_block(&mut self) -> Result<Expr, DirtError> {
        self.expect(Tok::LBrace)?;
        if matches!(self.peek(), Tok::EqEq) {
            self.bump();
            self.expect(Tok::RBrace)?;
            return Ok(Expr { node_id: self.alloc_id(), kind: ExprKind::Refl });
        }
        let expr = self.parse_block_inner()?;
        self.expect(Tok::RBrace)?;
        Ok(expr)
    }

    fn parse_block_inner(&mut self) -> Result<Expr, DirtError> {
        if matches!(self.peek(), Tok::Ident(s) if s == "let") {
            let id = self.alloc_id();
            self.bump();
            let reusable = if matches!(self.peek(), Tok::Plus) {
                self.bump();
                true
            } else {
                false
            };
            let name = self.expect_ident()?;
            if !is_snake_case(&name) && !name.starts_with('_') {
                return Err(DirtError::new("InvalidCasing", format!("let variable '{}' must be snake_case", name), None));
            }
            self.expect(Tok::Eq)?;
            let value = self.parse_expr()?;
            self.expect(Tok::Semi)?;
            let body = self.parse_block_inner()?;
            Ok(Expr {
                node_id: id,
                kind: ExprKind::Let {
                    name,
                    reusable,
                    value: Box::new(value),
                    body: Box::new(body),
                },
            })
        } else if matches!(self.peek(), Tok::Ident(s) if s == "assert") {
            let id = self.alloc_id();
            self.bump();
            let cond = self.parse_expr()?;
            let rest = if matches!(self.peek(), Tok::Semi) {
                self.bump();
                if matches!(self.peek(), Tok::RBrace) {
                    Expr { node_id: self.alloc_id(), kind: ExprKind::LitUnit }
                } else {
                    self.parse_block_inner()?
                }
            } else {
                Expr { node_id: self.alloc_id(), kind: ExprKind::LitUnit }
            };
            Ok(Expr {
                node_id: id,
                kind: ExprKind::Assert {
                    cond: Box::new(cond),
                    rest: Box::new(rest),
                },
            })
        } else {
            self.parse_expr()
        }
    }

    fn parse_expr(&mut self) -> Result<Expr, DirtError> {
        self.parse_or()
    }

    fn parse_or(&mut self) -> Result<Expr, DirtError> {
        let mut lhs = self.parse_and()?;
        while matches!(self.peek(), Tok::OrOr) {
            self.bump();
            let rhs = self.parse_and()?;
            lhs = Expr {
                node_id: self.alloc_id(),
                kind: ExprKind::BinOp { op: BinOp::Or, lhs: Box::new(lhs), rhs: Box::new(rhs) },
            };
        }
        Ok(lhs)
    }

    fn parse_and(&mut self) -> Result<Expr, DirtError> {
        let mut lhs = self.parse_cmp()?;
        while matches!(self.peek(), Tok::AndAnd) {
            self.bump();
            let rhs = self.parse_cmp()?;
            lhs = Expr {
                node_id: self.alloc_id(),
                kind: ExprKind::BinOp { op: BinOp::And, lhs: Box::new(lhs), rhs: Box::new(rhs) },
            };
        }
        Ok(lhs)
    }

    fn parse_cmp(&mut self) -> Result<Expr, DirtError> {
        let mut lhs = self.parse_add()?;
        loop {
            let op = match self.peek() {
                Tok::EqEq => BinOp::Eq,
                Tok::BangEq => BinOp::Ne,
                Tok::LAngle => BinOp::Lt,
                Tok::Le => BinOp::Le,
                Tok::RAngle => BinOp::Gt,
                Tok::Ge => BinOp::Ge,
                _ => break,
            };
            self.bump();
            let rhs = self.parse_add()?;
            lhs = Expr {
                node_id: self.alloc_id(),
                kind: ExprKind::BinOp { op, lhs: Box::new(lhs), rhs: Box::new(rhs) },
            };
        }
        Ok(lhs)
    }

    fn parse_add(&mut self) -> Result<Expr, DirtError> {
        let mut lhs = self.parse_postfix()?;
        while matches!(self.peek(), Tok::Plus) {
            self.bump();
            let rhs = self.parse_postfix()?;
            lhs = Expr {
                node_id: self.alloc_id(),
                kind: ExprKind::BinOp { op: BinOp::Add, lhs: Box::new(lhs), rhs: Box::new(rhs) },
            };
        }
        Ok(lhs)
    }

    fn parse_postfix(&mut self) -> Result<Expr, DirtError> {
        let mut expr = self.parse_primary()?;
        loop {
            if matches!(self.peek(), Tok::Dot) {
                self.bump();
                let member = self.expect_ident()?;
                if matches!(self.peek(), Tok::LParen) {
                    let args = self.parse_arg_list()?;
                    expr = Expr {
                        node_id: self.alloc_id(),
                        kind: ExprKind::MethodCall {
                            recv: Box::new(expr),
                            method: member,
                            args,
                        },
                    };
                } else {
                    expr = Expr {
                        node_id: self.alloc_id(),
                        kind: ExprKind::FieldAccess {
                            base: Box::new(expr),
                            field: member,
                        },
                    };
                }
            } else if matches!(self.peek(), Tok::Question) {
                self.bump();
                expr = Expr {
                    node_id: self.alloc_id(),
                    kind: ExprKind::Try(Box::new(expr)),
                };
            } else {
                break;
            }
        }
        Ok(expr)
    }

    fn parse_arg_list(&mut self) -> Result<Vec<Expr>, DirtError> {
        self.expect(Tok::LParen)?;
        let mut args = Vec::new();
        while !matches!(self.peek(), Tok::RParen | Tok::Eof) {
            args.push(self.parse_expr()?);
            if matches!(self.peek(), Tok::Comma) {
                self.bump();
            } else {
                break;
            }
        }
        self.expect(Tok::RParen)?;
        Ok(args)
    }

    fn parse_ctor_fields(&mut self) -> Result<Vec<(String, Expr)>, DirtError> {
        self.expect(Tok::LBrace)?;
        let mut fields = Vec::new();
        while !matches!(self.peek(), Tok::RBrace | Tok::Eof) {
            let fname = self.expect_ident()?;
            let val = if matches!(self.peek(), Tok::Colon) {
                self.bump();
                self.parse_expr()?
            } else {
                Expr { node_id: self.alloc_id(), kind: ExprKind::Var(fname.clone()) }
            };
            fields.push((fname, val));
            if matches!(self.peek(), Tok::Comma) {
                self.bump();
            } else {
                break;
            }
        }
        self.expect(Tok::RBrace)?;
        Ok(fields)
    }

    fn parse_primary(&mut self) -> Result<Expr, DirtError> {
        match self.peek().clone() {
            Tok::Int(n) => {
                self.bump();
                Ok(Expr { node_id: self.alloc_id(), kind: ExprKind::LitU64(n) })
            }
            Tok::Minus => {
                self.bump();
                match self.bump() {
                    Tok::Int(n) => Ok(Expr { node_id: self.alloc_id(), kind: ExprKind::LitI64(-(n as i64)) }),
                    other => Err(DirtError::new("SyntaxError", format!("expected integer after '-', got {:?}", other), None)),
                }
            }
            Tok::Str(s) => {
                self.bump();
                Ok(Expr { node_id: self.alloc_id(), kind: ExprKind::LitStr(s) })
            }
            Tok::Question => {
                self.bump();
                let name = self.expect_ident()?;
                Ok(Expr { node_id: self.alloc_id(), kind: ExprKind::Hole(name) })
            }
            Tok::LParen => {
                self.bump();
                if matches!(self.peek(), Tok::RParen) {
                    self.bump();
                    return Ok(Expr { node_id: self.alloc_id(), kind: ExprKind::LitUnit });
                }
                let inner = self.parse_expr()?;
                self.expect(Tok::RParen)?;
                Ok(inner)
            }
            Tok::LBrace => self.parse_block(),
            Tok::Ident(s) if s == "true" => {
                self.bump();
                Ok(Expr { node_id: self.alloc_id(), kind: ExprKind::LitBool(true) })
            }
            Tok::Ident(s) if s == "false" => {
                self.bump();
                Ok(Expr { node_id: self.alloc_id(), kind: ExprKind::LitBool(false) })
            }
            Tok::Ident(s) if s == "if" => {
                // Desugar `if cond { a } else { b }` directly to canonical Match (Axiom A3)!
                let id = self.alloc_id();
                self.bump();
                let cond = self.parse_expr()?;
                let then_branch = self.parse_block()?;
                self.expect_kw("else")?;
                let else_branch = if matches!(self.peek(), Tok::Ident(k) if k == "if") {
                    self.parse_primary()?
                } else {
                    self.parse_block()?
                };
                Ok(Expr {
                    node_id: id,
                    kind: ExprKind::Match {
                        scrutinee: Box::new(cond),
                        arms: vec![
                            MatchArm { pat: Pattern::LitBool(true), body: then_branch },
                            MatchArm { pat: Pattern::LitBool(false), body: else_branch },
                        ],
                    },
                })
            }
            Tok::Ident(s) if s == "rewrite" => {
                let id = self.alloc_id();
                self.bump();
                let eq_proof = self.parse_expr()?;
                self.expect_kw("in")?;
                let body = self.parse_expr()?;
                Ok(Expr {
                    node_id: id,
                    kind: ExprKind::Rewrite {
                        eq_proof: Box::new(eq_proof),
                        body: Box::new(body),
                    },
                })
            }
            Tok::Ident(s) if s == "provide" => {
                let id = self.alloc_id();
                self.bump();
                self.expect(Tok::LBrace)?;
                let mut layer = self.expect_ident()?;
                while matches!(self.peek(), Tok::Dot) {
                    self.bump();
                    let seg = self.expect_ident()?;
                    layer.push('.');
                    layer.push_str(&seg);
                }
                self.expect(Tok::RBrace)?;
                let body = self.parse_block()?;
                Ok(Expr {
                    node_id: id,
                    kind: ExprKind::Provide {
                        layer,
                        body: Box::new(body),
                    },
                })
            }
            Tok::Ident(s) if s == "match" => {
                let id = self.alloc_id();
                self.bump();
                let scrutinee = self.parse_expr()?;
                self.expect(Tok::LBrace)?;
                let mut arms = Vec::new();
                while !matches!(self.peek(), Tok::RBrace | Tok::Eof) {
                    let pat = self.parse_pattern()?;
                    self.expect(Tok::FatArrow)?;
                    let body = self.parse_expr()?;
                    arms.push(MatchArm { pat, body });
                    if matches!(self.peek(), Tok::Comma) {
                        self.bump();
                    }
                }
                self.expect(Tok::RBrace)?;
                Ok(Expr {
                    node_id: id,
                    kind: ExprKind::Match { scrutinee: Box::new(scrutinee), arms },
                })
            }
            Tok::Ident(_) => {
                let mut name = self.expect_ident()?;
                // Handle Namespace.item paths (only when starting with PascalCase)
                while is_pascal_case(&name.split('.').next().unwrap_or(""))
                    && matches!(self.peek(), Tok::Dot)
                    && matches!(self.peek2(), Tok::Ident(_))
                {
                    // Peek ahead: if next is a method call on a value? No, PascalCase prefix is a namespace/type!
                    self.bump();
                    let seg = self.expect_ident()?;
                    name.push('.');
                    name.push_str(&seg);
                }

                // Enum variant: `Type::Variant` (optionally `{ ... }` or `(arg)`)
                if matches!(self.peek(), Tok::ColonColon) {
                    self.bump();
                    let variant = self.expect_ident()?;
                    let fields = if matches!(self.peek(), Tok::LBrace) {
                        self.parse_ctor_fields()?
                    } else if matches!(self.peek(), Tok::LParen) {
                        let args = self.parse_arg_list()?;
                        args.into_iter()
                            .enumerate()
                            .map(|(idx, e)| (idx.to_string(), e))
                            .collect()
                    } else {
                        Vec::new()
                    };
                    return Ok(Expr {
                        node_id: self.alloc_id(),
                        kind: ExprKind::Ctor { ty: name, variant: Some(variant), fields },
                    });
                }

                // Struct/Error literal: `Type { ... }`
                if is_pascal_case(name.split('.').last().unwrap_or("")) && matches!(self.peek(), Tok::LBrace) {
                    let fields = self.parse_ctor_fields()?;
                    return Ok(Expr {
                        node_id: self.alloc_id(),
                        kind: ExprKind::Ctor { ty: name, variant: None, fields },
                    });
                }

                // Function call: `foo(a, b)`
                if matches!(self.peek(), Tok::LParen) {
                    let args = self.parse_arg_list()?;
                    return Ok(Expr {
                        node_id: self.alloc_id(),
                        kind: ExprKind::Call { callee: name, args },
                    });
                }

                Ok(Expr { node_id: self.alloc_id(), kind: ExprKind::Var(name) })
            }
            other => Err(DirtError::new(
                "SyntaxError",
                format!("unexpected token {:?} in expression", other),
                None,
            )),
        }
    }

    fn parse_pattern(&mut self) -> Result<Pattern, DirtError> {
        match self.peek().clone() {
            Tok::Ident(s) if s == "_" => {
                self.bump();
                Ok(Pattern::Wildcard)
            }
            Tok::Ident(s) if s == "true" => {
                self.bump();
                Ok(Pattern::LitBool(true))
            }
            Tok::Ident(s) if s == "false" => {
                self.bump();
                Ok(Pattern::LitBool(false))
            }
            Tok::Int(n) => {
                self.bump();
                Ok(Pattern::LitU64(n))
            }
            Tok::Ident(_) => {
                let mut name = self.expect_ident()?;
                while is_pascal_case(&name.split('.').next().unwrap_or(""))
                    && matches!(self.peek(), Tok::Dot)
                    && matches!(self.peek2(), Tok::Ident(_))
                {
                    self.bump();
                    let seg = self.expect_ident()?;
                    name.push('.');
                    name.push_str(&seg);
                }
                if matches!(self.peek(), Tok::ColonColon) {
                    self.bump();
                    let variant = self.expect_ident()?;
                    let fields = if matches!(self.peek(), Tok::LBrace) {
                        self.expect(Tok::LBrace)?;
                        let mut fs = Vec::new();
                        while !matches!(self.peek(), Tok::RBrace | Tok::Eof) {
                            let fname = self.expect_ident()?;
                            let bind = if matches!(self.peek(), Tok::Colon) {
                                self.bump();
                                self.expect_ident()?
                            } else {
                                fname.clone()
                            };
                            fs.push((fname, bind));
                            if matches!(self.peek(), Tok::Comma) {
                                self.bump();
                            } else {
                                break;
                            }
                        }
                        self.expect(Tok::RBrace)?;
                        fs
                    } else if matches!(self.peek(), Tok::LParen) {
                        self.expect(Tok::LParen)?;
                        let mut fs = Vec::new();
                        let mut idx = 0usize;
                        while !matches!(self.peek(), Tok::RParen | Tok::Eof) {
                            let bind = self.expect_ident()?;
                            fs.push((idx.to_string(), bind));
                            idx += 1;
                            if matches!(self.peek(), Tok::Comma) {
                                self.bump();
                            } else {
                                break;
                            }
                        }
                        self.expect(Tok::RParen)?;
                        fs
                    } else {
                        Vec::new()
                    };
                    return Ok(Pattern::Ctor { ty: name, variant: Some(variant), fields });
                }
                Ok(Pattern::Var(name))
            }
            other => Err(DirtError::new(
                "SyntaxError",
                format!("unexpected token {:?} in pattern", other),
                None,
            )),
        }
    }
}

pub fn parse_decl(src: &str) -> Result<Decl, DirtError> {
    let toks = lex(src)?;
    let mut parser = Parser::new(toks);
    parser.parse_decl()
}

/// Parse one or more top-level declarations from a single stdin stream (batch `dirt tee`).
pub fn parse_decls(src: &str) -> Result<Vec<Decl>, DirtError> {
    let toks = lex(src)?;
    let mut parser = Parser::new(toks);
    let mut decls = Vec::new();
    while !matches!(parser.peek(), Tok::Eof) {
        decls.push(parser.parse_decl_item()?);
    }
    if decls.is_empty() {
        return Err(DirtError::new("InvalidInput", "no declarations found in input", None));
    }
    Ok(decls)
}
