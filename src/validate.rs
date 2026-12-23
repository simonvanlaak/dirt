use crate::schema::DEF_KINDS;

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct DirtError {
    pub code: &'static str,
    pub detail: String,
    pub hint: Option<String>,
}

impl DirtError {
    pub fn new(code: &'static str, detail: impl Into<String>, hint: Option<&str>) -> Self {
        Self {
            code,
            detail: detail.into(),
            hint: hint.map(|s| s.to_string()),
        }
    }
}

pub fn is_pascal_case(s: &str) -> bool {
    let mut chars = s.chars();
    match chars.next() {
        Some(c) if c.is_ascii_uppercase() => {}
        _ => return false,
    }
    chars.all(|c| c.is_ascii_alphanumeric())
}

pub fn is_snake_case(s: &str) -> bool {
    let mut chars = s.chars();
    match chars.next() {
        Some(c) if c.is_ascii_lowercase() => {}
        _ => return false,
    }
    !s.ends_with('_') && !s.contains("__") && chars.all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || c == '_')
}

/// Validate def kind and strict casing rules (Axiom A3).
/// Namespace prefixes must be PascalCase; leaf name depends on kind.
pub fn validate_def_name(name: &str, kind: &str) -> Result<(), DirtError> {
    if !DEF_KINDS.contains(&kind) {
        return Err(DirtError::new(
            "InvalidDefKind",
            format!("unknown kind '{}'", kind),
            Some(&format!("use one of: {}", DEF_KINDS.join(", "))),
        ));
    }
    let parts: Vec<&str> = name.split('.').collect();
    if parts.is_empty() || parts.iter().any(|p| p.is_empty()) {
        return Err(DirtError::new(
            "InvalidName",
            format!("malformed def name '{}'", name),
            Some("use Namespace.item_name or item_name"),
        ));
    }
    for ns in &parts[..parts.len() - 1] {
        if !is_pascal_case(ns) {
            return Err(DirtError::new(
                "InvalidCasing",
                format!("namespace '{}' in '{}' must be PascalCase", ns, name),
                Some("capitalize namespace segments, e.g. Parser.lex"),
            ));
        }
    }
    let leaf = parts[parts.len() - 1];
    let needs_pascal = matches!(kind, "struct" | "enum" | "error" | "effect" | "layer");
    if needs_pascal && !is_pascal_case(leaf) {
        return Err(DirtError::new(
            "InvalidCasing",
            format!("{} '{}' must be PascalCase", kind, leaf),
            Some("use PascalCase for types, structs, enums, errors, effects, and layers"),
        ));
    }
    if !needs_pascal && !is_snake_case(leaf) {
        return Err(DirtError::new(
            "InvalidCasing",
            format!("{} '{}' must be snake_case", kind, leaf),
            Some("use snake_case for fn, law, proof, and host_test"),
        ));
    }
    Ok(())
}

/// Reject `//` and `/*` comments outside string literals (Axiom A2).
pub fn reject_comments(source: &str) -> Result<(), DirtError> {
    let bytes = source.as_bytes();
    let mut i = 0;
    let mut in_string = false;
    while i < bytes.len() {
        let b = bytes[i];
        if in_string {
            if b == b'\\' && i + 1 < bytes.len() {
                i += 2;
                continue;
            }
            if b == b'"' {
                in_string = false;
            }
            i += 1;
            continue;
        }
        if b == b'"' {
            in_string = true;
            i += 1;
            continue;
        }
        if b == b'/' && i + 1 < bytes.len() {
            let next = bytes[i + 1];
            if next == b'/' || next == b'*' {
                return Err(DirtError::new(
                    "CommentsForbidden",
                    "comments (// or /* */) are forbidden in Dirt code (Axiom A2)",
                    Some("express guarantees as types, needs, errors, laws, or @budget"),
                ));
            }
        }
        i += 1;
    }
    Ok(())
}

/// Canonicalize a comma-separated list (e.g. effects or errors): trim, dedup, sort.
pub fn canonicalize_csv(raw: &str) -> String {
    let mut items: Vec<&str> = raw
        .split(',')
        .map(|s| s.trim())
        .filter(|s| !s.is_empty())
        .collect();
    items.sort_unstable();
    items.dedup();
    items.join(",")
}
