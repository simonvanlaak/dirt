/// Typed S-expression builder for Z3 SMT-LIB2 emission.
/// Eliminates raw string-templating syntax bugs (extra parens, escaping, shadowing).
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum SExpr {
    Atom(String),
    List(Vec<SExpr>),
}

impl SExpr {
    pub fn atom(s: impl Into<String>) -> Self {
        SExpr::Atom(s.into())
    }

    pub fn list(items: Vec<SExpr>) -> Self {
        SExpr::List(items)
    }

    pub fn call(head: impl Into<String>, mut args: Vec<SExpr>) -> Self {
        let h = head.into();
        if args.is_empty() {
            SExpr::Atom(h)
        } else {
            let mut items = Vec::with_capacity(args.len() + 1);
            items.push(SExpr::Atom(h));
            items.append(&mut args);
            SExpr::List(items)
        }
    }

    pub fn render(&self) -> String {
        match self {
            SExpr::Atom(s) => s.clone(),
            SExpr::List(items) => {
                let inner: Vec<String> = items.iter().map(SExpr::render).collect();
                format!("({})", inner.join(" "))
            }
        }
    }
}
