/// Render a TOON-style table:
///   name[N]{col1,col2,...}:
///     val1,val2,...
pub fn toon_table(name: &str, cols: &[&str], rows: &[Vec<String>]) -> String {
    let mut out = String::new();
    out.push_str(&format!("{}[{}]{{{}}}:\n", name, rows.len(), cols.join(",")));
    for row in rows {
        out.push_str("  ");
        for (i, cell) in row.iter().enumerate() {
            if i > 0 {
                out.push(',');
            }
            out.push_str(&escape_toon_cell(cell));
        }
        out.push('\n');
    }
    out
}

fn escape_toon_cell(s: &str) -> String {
    if s.is_empty() {
        return "-".to_string();
    }
    if s.contains(',') || s.contains('\n') || s.contains('"') {
        let escaped = s.replace('\\', "\\\\").replace('"', "\\\"").replace('\n', "\\n");
        format!("\"{}\"", escaped)
    } else {
        s.to_string()
    }
}

/// Render a compact YAML error diagnostic (no JSON).
pub fn yaml_error(code: &str, detail: &str, hint: Option<&str>) -> String {
    let mut out = String::new();
    out.push_str(&format!("error: {}\n", code));
    out.push_str(&format!("detail: {}\n", detail));
    if let Some(h) = hint {
        out.push_str(&format!("hint: {}\n", h));
    }
    out
}

/// Render a compact YAML key-value mapping.
pub fn yaml_kv(pairs: &[(&str, String)]) -> String {
    let mut out = String::new();
    for (k, v) in pairs {
        out.push_str(&format!("{}: {}\n", k, v));
    }
    out
}

pub fn hex_encode(bytes: &[u8]) -> String {
    const HEX: &[u8; 16] = b"0123456789abcdef";
    let mut out = String::with_capacity(bytes.len() * 2);
    for &b in bytes {
        out.push(HEX[(b >> 4) as usize] as char);
        out.push(HEX[(b & 0x0f) as usize] as char);
    }
    out
}
