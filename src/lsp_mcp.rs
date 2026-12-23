use std::io::{self, BufRead, Read, Write};
use std::path::Path;

use crate::db::DirtDb;
use crate::validate::DirtError;

/// Stage 3.3: Lightweight LSP server (`dirt lsp`) over Content-Length framed stdin/stdout.
/// Answers `initialize`, `workspace/symbol`, `shutdown`, and `exit` directly from `.dirt.db`.
pub fn run_lsp(db_path: &Path) -> Result<String, DirtError> {
    let stdin = io::stdin();
    let stdout = io::stdout();
    let mut reader = io::BufReader::new(stdin.lock());
    let mut writer = stdout.lock();

    loop {
        let mut content_len: usize = 0;
        let mut header_line = String::new();
        loop {
            header_line.clear();
            let n = reader
                .read_line(&mut header_line)
                .map_err(|e| DirtError::new("IoFailed", e.to_string(), None))?;
            if n == 0 {
                return Ok(String::new());
            }
            let trimmed = header_line.trim();
            if trimmed.is_empty() {
                break;
            }
            if let Some(rest) = trimmed.strip_prefix("Content-Length:") {
                content_len = rest.trim().parse::<usize>().unwrap_or(0);
            }
        }
        if content_len == 0 || content_len > 16 * 1024 * 1024 {
            continue;
        }
        let mut body = vec![0u8; content_len];
        reader
            .read_exact(&mut body)
            .map_err(|e| DirtError::new("IoFailed", e.to_string(), None))?;
        let msg = String::from_utf8_lossy(&body);
        let id = extract_json_id(&msg);
        let method = extract_json_string(&msg, "method").unwrap_or_default();

        match method.as_str() {
            "initialize" => {
                let resp = format!(
                    "{{\"jsonrpc\":\"2.0\",\"id\":{},\"result\":{{\"capabilities\":{{\"workspaceSymbolProvider\":true,\"hoverProvider\":true}},\"serverInfo\":{{\"name\":\"dirt-lsp\",\"version\":\"0.1.0\"}}}}}}",
                    id
                );
                write_lsp_frame(&mut writer, &resp)?;
            }
            "workspace/symbol" => {
                let syms = if let Ok(db) = DirtDb::open(db_path) {
                    db.ls(None).unwrap_or_default()
                } else {
                    String::new()
                };
                let escaped = json_escape(&syms);
                let resp = format!(
                    "{{\"jsonrpc\":\"2.0\",\"id\":{},\"result\":[{{\"name\":\"dirt_workspace\",\"kind\":2,\"detail\":\"{}\"}}]}}",
                    id, escaped
                );
                write_lsp_frame(&mut writer, &resp)?;
            }
            "shutdown" => {
                let resp = format!("{{\"jsonrpc\":\"2.0\",\"id\":{},\"result\":null}}", id);
                write_lsp_frame(&mut writer, &resp)?;
            }
            "exit" => return Ok(String::new()),
            _ => {}
        }
    }
}

/// Stage 3.3: Lightweight MCP server (`dirt mcp`) exposing Dirt DB queries as MCP tools.
pub fn run_mcp(db_path: &Path) -> Result<String, DirtError> {
    let stdin = io::stdin();
    let stdout = io::stdout();
    let reader = io::BufReader::new(stdin.lock());
    let mut writer = stdout.lock();

    for line_res in reader.lines() {
        let line = line_res.map_err(|e| DirtError::new("IoFailed", e.to_string(), None))?;
        let trimmed = line.trim();
        if trimmed.is_empty() {
            continue;
        }
        let id = extract_json_id(trimmed);
        let method = extract_json_string(trimmed, "method").unwrap_or_default();
        match method.as_str() {
            "initialize" => {
                let resp = format!(
                    "{{\"jsonrpc\":\"2.0\",\"id\":{},\"result\":{{\"protocolVersion\":\"2024-11-05\",\"serverInfo\":{{\"name\":\"dirt-mcp\",\"version\":\"0.1.0\"}},\"capabilities\":{{\"tools\":{{}}}}}}}}\n",
                    id
                );
                writer.write_all(resp.as_bytes()).map_err(|e| DirtError::new("IoFailed", e.to_string(), None))?;
                writer.flush().map_err(|e| DirtError::new("IoFailed", e.to_string(), None))?;
            }
            "tools/list" => {
                let resp = format!(
                    "{{\"jsonrpc\":\"2.0\",\"id\":{},\"result\":{{\"tools\":[{{\"name\":\"dirt_ls\",\"description\":\"List definitions in .dirt.db\"}},{{\"name\":\"dirt_check\",\"description\":\"Typecheck and prove laws in .dirt.db\"}}]}}}}\n",
                    id
                );
                writer.write_all(resp.as_bytes()).map_err(|e| DirtError::new("IoFailed", e.to_string(), None))?;
                writer.flush().map_err(|e| DirtError::new("IoFailed", e.to_string(), None))?;
            }
            "tools/call" => {
                let tool = extract_json_string(trimmed, "name").unwrap_or_default();
                let out = if let Ok(db) = DirtDb::open(db_path) {
                    if tool == "dirt_check" {
                        db.check(None, false).unwrap_or_else(|e| e.detail)
                    } else {
                        db.ls(None).unwrap_or_else(|e| e.detail)
                    }
                } else {
                    "db not initialized".to_string()
                };
                let resp = format!(
                    "{{\"jsonrpc\":\"2.0\",\"id\":{},\"result\":{{\"content\":[{{\"type\":\"text\",\"text\":\"{}\"}}]}}}}\n",
                    id,
                    json_escape(&out)
                );
                writer.write_all(resp.as_bytes()).map_err(|e| DirtError::new("IoFailed", e.to_string(), None))?;
                writer.flush().map_err(|e| DirtError::new("IoFailed", e.to_string(), None))?;
            }
            _ => {}
        }
    }
    Ok(String::new())
}

fn write_lsp_frame(writer: &mut impl Write, body: &str) -> Result<(), DirtError> {
    let frame = format!("Content-Length: {}\r\n\r\n{}", body.len(), body);
    writer
        .write_all(frame.as_bytes())
        .map_err(|e| DirtError::new("IoFailed", e.to_string(), None))?;
    writer
        .flush()
        .map_err(|e| DirtError::new("IoFailed", e.to_string(), None))
}

fn extract_json_string(msg: &str, key: &str) -> Option<String> {
    let needle = format!("\"{}\"", key);
    let pos = msg.find(&needle)?;
    let rest = &msg[pos + needle.len()..];
    let colon = rest.find(':')?;
    let after = rest[colon + 1..].trim_start();
    if !after.starts_with('"') {
        return None;
    }
    let mut out = String::new();
    let mut chars = after[1..].chars();
    while let Some(c) = chars.next() {
        if c == '\\' {
            if let Some(esc) = chars.next() {
                out.push(esc);
            }
        } else if c == '"' {
            return Some(out);
        } else {
            out.push(c);
        }
    }
    None
}

fn extract_json_id(msg: &str) -> String {
    if let Some(pos) = msg.find("\"id\"") {
        let rest = &msg[pos + 4..];
        if let Some(colon) = rest.find(':') {
            let after = rest[colon + 1..].trim_start();
            if after.starts_with('"') {
                // P1 #13: Properly preserve full quoted string IDs like "request_1"!
                let mut out = String::from("\"");
                let mut chars = after[1..].chars();
                while let Some(c) = chars.next() {
                    if c == '\\' {
                        out.push(c);
                        if let Some(esc) = chars.next() {
                            out.push(esc);
                        }
                    } else if c == '"' {
                        out.push('"');
                        return out;
                    } else {
                        out.push(c);
                    }
                }
            } else {
                let tok: String = after
                    .chars()
                    .take_while(|c| c.is_ascii_digit() || *c == '-')
                    .collect();
                if !tok.is_empty() {
                    return tok;
                }
            }
        }
    }
    "1".to_string()
}

fn json_escape(s: &str) -> String {
    s.replace('\\', "\\\\")
        .replace('"', "\\\"")
        .replace('\n', "\\n")
        .replace('\r', "")
}
