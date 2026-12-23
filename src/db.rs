use std::collections::{BTreeMap, BTreeSet, HashSet, VecDeque};
use std::fs;
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

use rusqlite::{Connection, OpenFlags, OptionalExtension, params};

use crate::ast::{
    Decl, TypeExpr, collect_external_refs, dump_ast_yaml, encode_canonical_decl, fmt_type,
    validate_decl_semantics,
};
use crate::bundle::{Bundle, BundleBinding, BundleDef, read_bundle, write_bundle};
use crate::check::{ModuleEnv, check_decl};
use crate::codegen::{compile_c, emit_c};
use crate::eval::{EvalCtx, Value, eval_expr, eval_expr_ctx};
use crate::format::{hex_encode, toon_table, yaml_kv};
use crate::parser::{parse_decl, parse_decls};
use crate::prover::{ProofOutcome, prove_law, run_mutation_gate};
use crate::schema::SCHEMA_SQL;
use crate::validate::{DirtError, canonicalize_csv, reject_comments, validate_def_name};

const CHECKER_VERSION: &str = "dirt-coreir-z3-v6";

pub struct DirtDb {
    path: PathBuf,
    conn: Connection,
}

fn now_ms() -> i64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_millis() as i64)
        .unwrap_or(0)
}

fn hash_snapshot(
    parent_a: Option<&[u8]>,
    parent_b: Option<&[u8]>,
    bindings: &BTreeMap<(String, String), (i64, Vec<u8>)>,
) -> Vec<u8> {
    let mut hasher = blake3::Hasher::new();
    if let Some(p) = parent_a {
        hasher.update(p);
    }
    hasher.update(&[0]);
    if let Some(p) = parent_b {
        hasher.update(p);
    }
    hasher.update(&[0]);
    for ((name, kind), (ver, def_hash)) in bindings {
        hasher.update(name.as_bytes());
        hasher.update(&[0]);
        hasher.update(kind.as_bytes());
        hasher.update(&[0]);
        hasher.update(&ver.to_le_bytes());
        hasher.update(def_hash);
        hasher.update(&[0]);
    }
    hasher.finalize().as_bytes().to_vec()
}

fn sql_err(e: rusqlite::Error) -> DirtError {
    DirtError::new("DbError", e.to_string(), None)
}

fn parse_proposal_id(raw: &str) -> Result<i64, DirtError> {
    let stripped = raw.strip_prefix('p').or_else(|| raw.strip_prefix('#')).unwrap_or(raw);
    stripped.parse::<i64>().map_err(|_| {
        DirtError::new(
            "InvalidInput",
            format!("invalid proposal id '{}'", raw),
            Some("use p1, p2, ..."),
        )
    })
}

/// Split a multi-declaration Dirt source string into individual top-level declaration chunks
/// by tracking brace depth (0-depth boundaries).
fn split_decl_sources(src: &str, expected: usize) -> Vec<String> {
    if expected <= 1 {
        return vec![src.trim().to_string()];
    }
    let mut chunks = Vec::new();
    let bytes = src.as_bytes();
    let mut i = 0;
    let mut start = 0;
    let mut depth = 0i32;
    let mut in_str = false;
    let mut saw_brace = false;

    while i < bytes.len() {
        let b = bytes[i];
        if in_str {
            if b == b'\\' && i + 1 < bytes.len() {
                i += 2;
                continue;
            }
            if b == b'"' {
                in_str = false;
            }
            i += 1;
            continue;
        }
        if b == b'"' {
            in_str = true;
            i += 1;
            continue;
        }
        if b == b'{' {
            depth += 1;
            saw_brace = true;
        } else if b == b'}' {
            depth -= 1;
            if depth == 0 && saw_brace {
                // Don't split after `needs { Clock }` when the fn body `{ ... }` immediately follows!
                let mut k = i + 1;
                while k < bytes.len() && bytes[k].is_ascii_whitespace() {
                    k += 1;
                }
                if k < bytes.len() && bytes[k] == b'{' {
                    i += 1;
                    continue;
                }
                let piece = src[start..=i].trim();
                if !piece.is_empty() {
                    chunks.push(piece.to_string());
                }
                start = i + 1;
                saw_brace = false;
            }
        }
        i += 1;
    }
    let tail = src[start..].trim();
    if !tail.is_empty() {
        chunks.push(tail.to_string());
    }
    chunks
}

impl DirtDb {
    pub fn init(path: &Path) -> Result<String, DirtError> {
        let conn = Connection::open(path).map_err(sql_err)?;
        conn.execute_batch(SCHEMA_SQL).map_err(sql_err)?;

        let existing: Option<String> = conn
            .query_row(
                "SELECT value FROM meta WHERE key = 'current_branch'",
                [],
                |r| r.get(0),
            )
            .optional()
            .map_err(sql_err)?;

        if existing.is_some() {
            return Ok(yaml_kv(&[
                ("status", "already_initialized".to_string()),
                ("db", path.display().to_string()),
            ]));
        }

        let empty_bindings: BTreeMap<(String, String), (i64, Vec<u8>)> = BTreeMap::new();
        let root_hash = hash_snapshot(None, None, &empty_bindings);
        let ts = now_ms();

        conn.execute_batch("BEGIN IMMEDIATE;").map_err(sql_err)?;
        let res = (|| -> Result<(), DirtError> {
            conn.execute(
                "INSERT INTO snapshots (hash, parent_a, parent_b, author, message, created_at) VALUES (?1, NULL, NULL, 'system', 'init', ?2)",
                params![root_hash, ts],
            )
            .map_err(sql_err)?;
            conn.execute(
                "INSERT INTO branches (name, snapshot_hash) VALUES ('main', ?1)",
                params![root_hash],
            )
            .map_err(sql_err)?;
            conn.execute(
                "INSERT INTO meta (key, value) VALUES ('current_branch', 'main')",
                [],
            )
            .map_err(sql_err)?;
            Ok(())
        })();

        match res {
            Ok(()) => conn.execute_batch("COMMIT;").map_err(sql_err)?,
            Err(e) => {
                let _ = conn.execute_batch("ROLLBACK;");
                return Err(e);
            }
        }

        Ok(yaml_kv(&[
            ("status", "initialized".to_string()),
            ("branch", "main".to_string()),
            ("db", path.display().to_string()),
        ]))
    }

    pub fn open(path: &Path) -> Result<Self, DirtError> {
        if !path.exists() {
            return Err(DirtError::new(
                "NotFound",
                format!("database '{}' does not exist", path.display()),
                Some("run `dirt init` first"),
            ));
        }
        let conn = Connection::open(path).map_err(sql_err)?;
        conn.execute_batch("PRAGMA foreign_keys = ON;")
            .map_err(sql_err)?;
        Ok(Self {
            path: path.to_path_buf(),
            conn,
        })
    }

    fn current_branch(&self) -> Result<String, DirtError> {
        self.conn
            .query_row(
                "SELECT value FROM meta WHERE key = 'current_branch'",
                [],
                |r| r.get(0),
            )
            .map_err(sql_err)
    }

    fn ensure_writable_branch(&self) -> Result<String, DirtError> {
        let branch = self.current_branch()?;
        if branch == "main" {
            return Err(DirtError::new(
                "BranchProtected",
                "direct edits to 'main' are forbidden",
                Some("create and switch to a branch first: `dirt branch create <name> && dirt branch switch <name>`, then `dirt propose --to main`"),
            ));
        }
        Ok(branch)
    }

    fn branch_snapshot(&self, branch: &str) -> Result<Vec<u8>, DirtError> {
        self.conn
            .query_row(
                "SELECT snapshot_hash FROM branches WHERE name = ?1",
                params![branch],
                |r| r.get(0),
            )
            .optional()
            .map_err(sql_err)?
            .ok_or_else(|| {
                DirtError::new(
                    "NotFound",
                    format!("branch '{}' not found", branch),
                    Some("run `dirt branch` to list branches"),
                )
            })
    }

    fn load_bindings(
        &self,
        snap_hash: &[u8],
    ) -> Result<BTreeMap<(String, String), (i64, Vec<u8>)>, DirtError> {
        let mut stmt = self
            .conn
            .prepare("SELECT name, kind, version, def_hash FROM snapshot_bindings WHERE snapshot_hash = ?1")
            .map_err(sql_err)?;
        let rows = stmt
            .query_map(params![snap_hash], |r| {
                Ok((
                    r.get::<_, String>(0)?,
                    r.get::<_, String>(1)?,
                    r.get::<_, i64>(2)?,
                    r.get::<_, Vec<u8>>(3)?,
                ))
            })
            .map_err(sql_err)?;
        let mut map = BTreeMap::new();
        for row in rows {
            let (name, kind, ver, hash) = row.map_err(sql_err)?;
            map.insert((name, kind), (ver, hash));
        }
        Ok(map)
    }

    fn commit_snapshot_cas(
        &self,
        branch: &str,
        expected_head: &[u8],
        parent_b: Option<&[u8]>,
        bindings: &BTreeMap<(String, String), (i64, Vec<u8>)>,
        author: &str,
        message: &str,
    ) -> Result<i64, DirtError> {
        let new_hash = hash_snapshot(Some(expected_head), parent_b, bindings);
        let ts = now_ms();

        self.conn.execute_batch("BEGIN IMMEDIATE;").map_err(sql_err)?;
        let res = (|| -> Result<i64, DirtError> {
            let existing_seq: Option<i64> = self
                .conn
                .query_row(
                    "SELECT seq_id FROM snapshots WHERE hash = ?1",
                    params![new_hash],
                    |r| r.get(0),
                )
                .optional()
                .map_err(sql_err)?;

            let seq_id = if let Some(seq) = existing_seq {
                seq
            } else {
                self.conn
                    .execute(
                        "INSERT INTO snapshots (hash, parent_a, parent_b, author, message, created_at) VALUES (?1, ?2, ?3, ?4, ?5, ?6)",
                        params![new_hash, expected_head, parent_b, author, message, ts],
                    )
                    .map_err(sql_err)?;
                let seq = self.conn.last_insert_rowid();
                let mut stmt = self
                    .conn
                    .prepare("INSERT INTO snapshot_bindings (snapshot_hash, name, kind, version, def_hash) VALUES (?1, ?2, ?3, ?4, ?5)")
                    .map_err(sql_err)?;
                for ((name, kind), (ver, def_hash)) in bindings {
                    stmt.execute(params![new_hash, name, kind, ver, def_hash])
                        .map_err(sql_err)?;
                }
                seq
            };

            let updated = self
                .conn
                .execute(
                    "UPDATE branches SET snapshot_hash = ?1 WHERE name = ?2 AND snapshot_hash = ?3",
                    params![new_hash, branch, expected_head],
                )
                .map_err(sql_err)?;

            if updated == 0 {
                return Err(DirtError::new(
                    "Conflict",
                    format!("branch '{}' head moved concurrently", branch),
                    Some("retry the operation against the latest branch head"),
                ));
            }
            Ok(seq_id)
        })();

        match res {
            Ok(seq) => {
                self.conn.execute_batch("COMMIT;").map_err(sql_err)?;
                Ok(seq)
            }
            Err(e) => {
                let _ = self.conn.execute_batch("ROLLBACK;");
                Err(e)
            }
        }
    }

    fn resolve_refs_on_bindings(
        bindings: &BTreeMap<(String, String), (i64, Vec<u8>)>,
        self_qualified: &str,
        refs: &BTreeSet<String>,
    ) -> Result<(BTreeMap<String, Vec<u8>>, Vec<Vec<u8>>), DirtError> {
        let ns_prefix = self_qualified.rsplit_once('.').map(|(ns, _)| ns);
        let mut resolved = BTreeMap::new();
        let mut dep_hashes = Vec::new();
        let mut seen_hashes = HashSet::new();

        for r in refs {
            // P0 #5: Unified resolution matching ModuleEnv::resolve_name:
            // 1. exact qualified name, 2. same-namespace, 3. unique cross-namespace short name (reject ambiguity!)
            let candidate = bindings
                .iter()
                .find(|((n, k), _)| n == r && k != "proof")
                .or_else(|| {
                    ns_prefix.and_then(|ns| {
                        let qual = format!("{}.{}", ns, r);
                        bindings.iter().find(|((n, k), _)| n == &qual && k != "proof")
                    })
                });
            let resolved_hash = if let Some((_, (_, hash))) = candidate {
                Some(hash.clone())
            } else {
                let short_matches: Vec<(&String, &Vec<u8>)> = bindings
                    .iter()
                    .filter(|((n, k), _)| k != "proof" && n.rsplit('.').next() == Some(r.as_str()))
                    .map(|((n, _), (_, h))| (n, h))
                    .collect();
                let distinct_names: HashSet<&String> = short_matches.iter().map(|(n, _)| *n).collect();
                if distinct_names.len() > 1 {
                    return Err(DirtError::new(
                        "AmbiguousName",
                        format!("short reference '{}' is ambiguous across namespaces", r),
                        Some("use a fully qualified name like `Ns.Name`"),
                    ));
                }
                short_matches.first().map(|(_, h)| (*h).clone())
            };
            if let Some(hash) = resolved_hash {
                resolved.insert(r.clone(), hash.clone());
                if seen_hashes.insert(hash.clone()) {
                    dep_hashes.push(hash);
                }
            }
        }
        Ok((resolved, dep_hashes))
    }

    pub fn tee(
        &self,
        name: &str,
        kind: &str,
        source: &str,
        type_sig: &str,
        effects: &str,
        errors: &str,
        author: &str,
        message: &str,
    ) -> Result<String, DirtError> {
        let branch = self.ensure_writable_branch()?;
        validate_def_name(name, kind)?;
        reject_comments(source)?;

        let canonical_source = source.trim();
        if canonical_source.is_empty() {
            return Err(DirtError::new(
                "InvalidInput",
                "empty definition source",
                Some("pipe valid Dirt code into `dirt tee <name>`"),
            ));
        }

        let parent_hash = self.branch_snapshot(&branch)?;
        let mut bindings = self.load_bindings(&parent_hash)?;

        // Parse & canonicalize all structured declarations
        let (ast_blob, def_hash, final_sig, canon_effects, canon_errors, dep_hashes) = {
            let decl = parse_decl(canonical_source)?;
            if decl.kind_str() != kind {
                return Err(DirtError::new(
                    "KindMismatch",
                    format!("--kind '{}' does not match parsed '{}'", kind, decl.kind_str()),
                    None,
                ));
            }
            validate_decl_semantics(&decl)?;
            let refs = collect_external_refs(&decl, name);
            let (resolved, deps) = Self::resolve_refs_on_bindings(&bindings, name, &refs)?;
            let (blob, hash) = encode_canonical_decl(&decl, &resolved);
            let effs = if effects.is_empty() {
                canonicalize_csv(&decl.effects().join(","))
            } else {
                canonicalize_csv(effects)
            };
            let sig = if type_sig.is_empty() {
                decl.type_sig()
            } else {
                type_sig.to_string()
            };
            (blob, hash, sig, effs, canonicalize_csv(errors), deps)
        };

        let ts = now_ms();
        self.conn
            .execute(
                "INSERT OR IGNORE INTO defs (hash, kind, ast, source, type_sig, effects, errors, created_at) VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8)",
                params![
                    def_hash,
                    kind,
                    ast_blob,
                    canonical_source,
                    final_sig,
                    canon_effects,
                    canon_errors,
                    ts
                ],
            )
            .map_err(sql_err)?;

        for dep in &dep_hashes {
            self.conn
                .execute(
                    "INSERT OR IGNORE INTO def_deps (def_hash, dep_hash) VALUES (?1, ?2)",
                    params![def_hash, dep],
                )
                .map_err(sql_err)?;
        }

        let key = (name.to_string(), kind.to_string());
        let old_hash_opt = bindings.get(&key).map(|(_, h)| h.clone());
        let (new_ver, changed) = match bindings.get(&key) {
            Some((old_ver, old_hash)) if old_hash == &def_hash => (*old_ver, false),
            Some((old_ver, _)) => (*old_ver + 1, true),
            None => (1, true),
        };

        let mut propagated = 0usize;
        if changed {
            bindings.insert(key, (new_ver, def_hash.clone()));

            // Auto-propagate to direct/transitive dependents on this branch when an existing def changed
            if let Some(old_h) = old_hash_opt {
                propagated = self.propagate_dependents(&mut bindings, &old_h, ts)?;
            }

            let snap_seq =
                self.commit_snapshot_cas(&branch, &parent_hash, None, &bindings, author, message)?;
            Ok(yaml_kv(&[
                ("name", name.to_string()),
                ("kind", kind.to_string()),
                ("ver", format!("v{}", new_ver)),
                ("branch", branch),
                ("snapshot", format!("s{}", snap_seq)),
                ("changed", "true".to_string()),
                ("propagated", propagated.to_string()),
            ]))
        } else {
            Ok(yaml_kv(&[
                ("name", name.to_string()),
                ("kind", kind.to_string()),
                ("ver", format!("v{}", new_ver)),
                ("branch", branch),
                ("changed", "false".to_string()),
                ("propagated", "0".to_string()),
            ]))
        }
    }

    fn propagate_dependents(
        &self,
        bindings: &mut BTreeMap<(String, String), (i64, Vec<u8>)>,
        _changed_old_hash: &[u8],
        ts: i64,
    ) -> Result<usize, DirtError> {
        // P0 #1: Fixed-point re-hashing across the snapshot so diamond graphs
        // (e.g. a -> f, z; z -> f) ALWAYS re-hash in dependency order with zero stale hashes!
        let mut total_propagated = 0usize;
        let mut touched: HashSet<(String, String)> = HashSet::new();
        let max_rounds = bindings.len().max(1) + 4;
        let mut converged = false;

        for _round in 0..max_rounds {
            let mut changed_in_round = false;
            let snapshot_keys: Vec<((String, String), i64, Vec<u8>)> = bindings
                .iter()
                .map(|(k, (v, h))| (k.clone(), *v, h.clone()))
                .collect();

            for ((dname, dkind), dver, dold_h) in snapshot_keys {
                let src: String = self
                    .conn
                    .query_row("SELECT source FROM defs WHERE hash = ?1", params![dold_h], |r| r.get(0))
                    .map_err(sql_err)?;
                if let Ok(decl) = parse_decl(&src) {
                    let refs = collect_external_refs(&decl, &dname);
                    let (resolved, deps) = Self::resolve_refs_on_bindings(bindings, &dname, &refs)?;
                    let (blob, new_h) = encode_canonical_decl(&decl, &resolved);
                    if new_h != dold_h {
                        let effs = canonicalize_csv(&decl.effects().join(","));
                        let sig = decl.type_sig();
                        self.conn
                            .execute(
                                "INSERT OR IGNORE INTO defs (hash, kind, ast, source, type_sig, effects, errors, created_at) VALUES (?1, ?2, ?3, ?4, ?5, ?6, '', ?7)",
                                params![new_h, dkind, blob, src, sig, effs, ts],
                            )
                            .map_err(sql_err)?;
                        for dep in &deps {
                            self.conn
                                .execute(
                                    "INSERT OR IGNORE INTO def_deps (def_hash, dep_hash) VALUES (?1, ?2)",
                                    params![new_h, dep],
                                )
                                .map_err(sql_err)?;
                        }
                        let next_ver = if touched.insert((dname.clone(), dkind.clone())) {
                            total_propagated += 1;
                            dver + 1
                        } else {
                            dver
                        };
                        bindings.insert((dname, dkind), (next_ver, new_h));
                        changed_in_round = true;
                    }
                }
            }
            if !changed_in_round {
                converged = true;
                break;
            }
        }
        if !converged {
            return Err(DirtError::new(
                "PropagationDiverged",
                "dependency hash propagation did not converge",
                Some("check for cyclic dependencies"),
            ));
        }
        Ok(total_propagated)
    }

    pub fn ls(&self, prefix: Option<&str>) -> Result<String, DirtError> {
        let branch = self.current_branch()?;
        let snap = self.branch_snapshot(&branch)?;
        let pfx = prefix.unwrap_or("");

        let mut stmt = self
            .conn
            .prepare(
                r#"
                SELECT sb.name, d.kind, sb.version, d.effects,
                       COALESCE((SELECT CASE WHEN v.prover != '' THEN v.status || '(' || v.prover || ')' ELSE v.status END
                                 FROM verdicts v WHERE v.law_hash = d.hash ORDER BY v.checked_at DESC LIMIT 1), 'unchecked')
                FROM snapshot_bindings sb
                JOIN defs d ON d.hash = sb.def_hash
                WHERE sb.snapshot_hash = ?1 AND sb.name LIKE ?2
                ORDER BY sb.name ASC, d.kind ASC
                "#,
            )
            .map_err(sql_err)?;

        let like_pat = format!("{}%", pfx);
        let mapped = stmt
            .query_map(params![snap, like_pat], |r| {
                Ok(vec![
                    r.get::<_, String>(0)?,
                    r.get::<_, String>(1)?,
                    format!("v{}", r.get::<_, i64>(2)?),
                    r.get::<_, String>(3)?,
                    r.get::<_, String>(4)?,
                ])
            })
            .map_err(sql_err)?;

        let mut rows = Vec::new();
        for r in mapped {
            rows.push(r.map_err(sql_err)?);
        }
        Ok(toon_table("defs", &["name", "kind", "ver", "effects", "status"], &rows))
    }

    fn ancestry_hashes(&self, start: Vec<u8>) -> Result<Vec<Vec<u8>>, DirtError> {
        let mut visited = HashSet::new();
        let mut order = Vec::new();
        let mut stack = vec![start];
        while let Some(h) = stack.pop() {
            if !visited.insert(h.clone()) {
                continue;
            }
            order.push(h.clone());
            let (pa, pb): (Option<Vec<u8>>, Option<Vec<u8>>) = self
                .conn
                .query_row(
                    "SELECT parent_a, parent_b FROM snapshots WHERE hash = ?1",
                    params![h],
                    |r| Ok((r.get(0)?, r.get(1)?)),
                )
                .map_err(sql_err)?;
            if let Some(b) = pb {
                stack.push(b);
            }
            if let Some(a) = pa {
                stack.push(a);
            }
        }
        Ok(order)
    }

    pub fn cat(
        &self,
        spec: &str,
        kind_filter: Option<&str>,
        show_hash: bool,
        show_why: bool,
    ) -> Result<String, DirtError> {
        // Wildcard namespace cat: `dirt cat Plow.*` or `dirt cat *` (1-call namespace read!)
        if let Some(prefix) = spec.strip_suffix('*') {
            let branch = self.current_branch()?;
            let head = self.branch_snapshot(&branch)?;
            let mut stmt = self
                .conn
                .prepare(
                    r#"
                    SELECT sb.name, sb.kind, sb.version, d.source, d.hash
                    FROM snapshot_bindings sb
                    JOIN defs d ON d.hash = sb.def_hash
                    WHERE sb.snapshot_hash = ?1 AND sb.name LIKE ?2
                    ORDER BY sb.name ASC, sb.kind ASC
                    "#,
                )
                .map_err(sql_err)?;
            let like_pat = format!("{}%", prefix);
            let rows = stmt
                .query_map(params![head, like_pat], |r| {
                    Ok((
                        r.get::<_, String>(0)?,
                        r.get::<_, String>(1)?,
                        r.get::<_, i64>(2)?,
                        r.get::<_, String>(3)?,
                        r.get::<_, Vec<u8>>(4)?,
                    ))
                })
                .map_err(sql_err)?;
            let mut out = String::new();
            let mut count = 0usize;
            for r in rows {
                let (n, k, v, src, h) = r.map_err(sql_err)?;
                if let Some(fk) = kind_filter && fk != k {
                    continue;
                }
                if count > 0 {
                    out.push('\n');
                }
                out.push_str(&format!("--- {} ({} v{}) ---\n", n, k, v));
                out.push_str(&src);
                if !src.ends_with('\n') {
                    out.push('\n');
                }
                if show_hash {
                    out.push_str(&format!("hash: {}\n", hex_encode(&h)));
                }
                count += 1;
            }
            if count == 0 {
                return Err(DirtError::new(
                    "NotFound",
                    format!("no definitions matching '{}'", spec),
                    None,
                ));
            }
            return Ok(out);
        }

        let (name, req_ver) = match spec.split_once("@v") {
            Some((n, v)) => {
                let parsed: i64 = v.parse().map_err(|_| {
                    DirtError::new(
                        "InvalidInput",
                        format!("invalid version '{}'", v),
                        Some("use Name@v1, Name@v2, ..."),
                    )
                })?;
                (n, Some(parsed))
            }
            None => (spec, None),
        };

        let branch = self.current_branch()?;
        let head = self.branch_snapshot(&branch)?;

        let mut matches: Vec<(String, String, Vec<u8>)> = Vec::new();
        if let Some(ver) = req_ver {
            let ancestors = self.ancestry_hashes(head)?;
            let mut seen_kinds = HashSet::new();
            for snap in ancestors {
                let mut stmt = self
                    .conn
                    .prepare(
                        r#"
                        SELECT sb.kind, d.source, d.hash
                        FROM snapshot_bindings sb
                        JOIN defs d ON d.hash = sb.def_hash
                        WHERE sb.snapshot_hash = ?1 AND sb.name = ?2 AND sb.version = ?3
                        "#,
                    )
                    .map_err(sql_err)?;
                let rows = stmt
                    .query_map(params![snap, name, ver], |r| {
                        Ok((r.get::<_, String>(0)?, r.get::<_, String>(1)?, r.get::<_, Vec<u8>>(2)?))
                    })
                    .map_err(sql_err)?;
                for r in rows {
                    let (k, src, h) = r.map_err(sql_err)?;
                    if let Some(fk) = kind_filter && fk != k {
                        continue;
                    }
                    if seen_kinds.insert(k.clone()) {
                        matches.push((k, src, h));
                    }
                }
                if !matches.is_empty() && kind_filter.is_some() {
                    break;
                }
            }
        } else {
            let mut stmt = self
                .conn
                .prepare(
                    r#"
                    SELECT sb.kind, d.source, d.hash
                    FROM snapshot_bindings sb
                    JOIN defs d ON d.hash = sb.def_hash
                    WHERE sb.snapshot_hash = ?1 AND sb.name = ?2
                    "#,
                )
                .map_err(sql_err)?;
            let rows = stmt
                .query_map(params![head, name], |r| {
                    Ok((r.get::<_, String>(0)?, r.get::<_, String>(1)?, r.get::<_, Vec<u8>>(2)?))
                })
                .map_err(sql_err)?;
            for r in rows {
                let (k, src, h) = r.map_err(sql_err)?;
                if let Some(fk) = kind_filter && fk != k {
                    continue;
                }
                matches.push((k, src, h));
            }
        }

        if matches.is_empty() {
            return Err(DirtError::new(
                "NotFound",
                format!("definition '{}' not found", spec),
                Some("run `dirt ls` to see definitions on the current branch"),
            ));
        }
        if matches.len() > 1 {
            let kinds: Vec<&str> = matches.iter().map(|(k, _, _)| k.as_str()).collect();
            return Err(DirtError::new(
                "AmbiguousName",
                format!("'{}' matches multiple kinds: {}", spec, kinds.join(", ")),
                Some("pass `--kind <kind>` to disambiguate, e.g. `dirt cat Math.add_zero --kind law`"),
            ));
        }

        let (_, src, hash) = &matches[0];
        let mut out = src.clone();
        if !out.ends_with('\n') {
            out.push('\n');
        }
        if show_hash {
            out.push_str(&format!("hash: {}\n", hex_encode(hash)));
        }
        if show_why {
            let mut stmt = self
                .conn
                .prepare(
                    r#"
                    SELECT s.seq_id, s.author, s.message
                    FROM snapshot_bindings sb
                    JOIN snapshots s ON s.hash = sb.snapshot_hash
                    WHERE sb.name = ?1 AND s.message != ''
                    ORDER BY s.seq_id DESC
                    LIMIT 10
                    "#,
                )
                .map_err(sql_err)?;
            let mut why_rows = Vec::new();
            let mapped = stmt
                .query_map(params![name], |r| {
                    Ok(vec![format!("s{}", r.get::<_, i64>(0)?), r.get(1)?, r.get(2)?])
                })
                .map_err(sql_err)?;
            for r in mapped {
                why_rows.push(r.map_err(sql_err)?);
            }
            if !why_rows.is_empty() {
                out.push('\n');
                out.push_str(&toon_table("why", &["snapshot", "author", "message"], &why_rows));
            }
        }
        Ok(out)
    }

    pub fn mv(&self, old_name: &str, new_name: &str, author: &str) -> Result<String, DirtError> {
        let branch = self.ensure_writable_branch()?;
        let parent = self.branch_snapshot(&branch)?;
        let mut bindings = self.load_bindings(&parent)?;

        let matching_keys: Vec<(String, String)> = bindings
            .keys()
            .filter(|(n, _)| n == old_name)
            .cloned()
            .collect();

        if matching_keys.is_empty() {
            return Err(DirtError::new(
                "NotFound",
                format!("definition '{}' not found on branch '{}'", old_name, branch),
                None,
            ));
        }

        let mut last_ver = 1;
        for key in matching_keys {
            let (_, kind) = &key;
            validate_def_name(new_name, kind)?;
            let new_key = (new_name.to_string(), kind.clone());
            if bindings.contains_key(&new_key) {
                return Err(DirtError::new(
                    "AlreadyExists",
                    format!("{} '{}' already exists on branch '{}'", kind, new_name, branch),
                    None,
                ));
            }
            let (ver, def_hash) = bindings.remove(&key).unwrap();
            last_ver = ver;
            bindings.insert(new_key, (ver, def_hash));
        }

        let snap_seq = self.commit_snapshot_cas(&branch, &parent, None, &bindings, author, "mv")?;

        Ok(yaml_kv(&[
            ("renamed", format!("{} -> {}", old_name, new_name)),
            ("ver", format!("v{}", last_ver)),
            ("reproofs_needed", "0".to_string()),
            ("snapshot", format!("s{}", snap_seq)),
        ]))
    }

    pub fn rm(&self, name: &str, author: &str) -> Result<String, DirtError> {
        let branch = self.ensure_writable_branch()?;
        let parent = self.branch_snapshot(&branch)?;
        let mut bindings = self.load_bindings(&parent)?;

        let matching_keys: Vec<(String, String)> = bindings
            .keys()
            .filter(|(n, _)| n == name)
            .cloned()
            .collect();

        if matching_keys.is_empty() {
            return Err(DirtError::new(
                "NotFound",
                format!("definition '{}' not found on branch '{}'", name, branch),
                None,
            ));
        }
        for key in matching_keys {
            bindings.remove(&key);
        }

        let snap_seq = self.commit_snapshot_cas(&branch, &parent, None, &bindings, author, "rm")?;
        Ok(yaml_kv(&[
            ("removed", name.to_string()),
            ("branch", branch),
            ("snapshot", format!("s{}", snap_seq)),
        ]))
    }

    pub fn branch_list(&self) -> Result<String, DirtError> {
        let current = self.current_branch()?;
        let mut stmt = self
            .conn
            .prepare(
                r#"
                SELECT b.name, s.seq_id
                FROM branches b
                JOIN snapshots s ON s.hash = b.snapshot_hash
                ORDER BY b.name ASC
                "#,
            )
            .map_err(sql_err)?;

        let mapped = stmt
            .query_map([], |r| {
                let name: String = r.get(0)?;
                let seq: i64 = r.get(1)?;
                let active = if name == current { "*" } else { "-" };
                Ok(vec![active.to_string(), name, format!("s{}", seq)])
            })
            .map_err(sql_err)?;

        let mut rows = Vec::new();
        for r in mapped {
            rows.push(r.map_err(sql_err)?);
        }
        Ok(toon_table("branches", &["active", "name", "snapshot"], &rows))
    }

    pub fn branch_create(&self, name: &str) -> Result<String, DirtError> {
        let current = self.current_branch()?;
        let snap = self.branch_snapshot(&current)?;
        let res = self.conn.execute(
            "INSERT INTO branches (name, snapshot_hash) VALUES (?1, ?2)",
            params![name, snap],
        );
        match res {
            Ok(_) => Ok(yaml_kv(&[
                ("created", name.to_string()),
                ("from", current),
            ])),
            Err(_) => Err(DirtError::new(
                "AlreadyExists",
                format!("branch '{}' already exists", name),
                None,
            )),
        }
    }

    pub fn branch_switch(&self, name: &str) -> Result<String, DirtError> {
        let _ = self.branch_snapshot(name)?;
        self.conn
            .execute(
                "UPDATE meta SET value = ?1 WHERE key = 'current_branch'",
                params![name],
            )
            .map_err(sql_err)?;
        Ok(yaml_kv(&[("branch", name.to_string())]))
    }

    pub fn branch_delete(&self, name: &str) -> Result<String, DirtError> {
        let current = self.current_branch()?;
        if name == current || name == "main" {
            return Err(DirtError::new(
                "Conflict",
                format!("cannot delete active or 'main' branch '{}'", name),
                None,
            ));
        }
        let changed = self
            .conn
            .execute("DELETE FROM branches WHERE name = ?1", params![name])
            .map_err(sql_err)?;
        if changed == 0 {
            return Err(DirtError::new(
                "NotFound",
                format!("branch '{}' not found", name),
                None,
            ));
        }
        Ok(yaml_kv(&[("deleted", name.to_string())]))
    }

    pub fn diff(&self, branch_a: &str, branch_b: &str) -> Result<String, DirtError> {
        let snap_a = self.branch_snapshot(branch_a)?;
        let snap_b = self.branch_snapshot(branch_b)?;
        let map_a = self.load_bindings(&snap_a)?;
        let map_b = self.load_bindings(&snap_b)?;

        let mut rows = Vec::new();
        for ((name, kind), (va, ha)) in &map_a {
            match map_b.get(&(name.clone(), kind.clone())) {
                None => {
                    let tag = if kind == "law" { "law_removed" } else { "removed" };
                    rows.push(vec![tag.into(), name.clone(), kind.clone(), format!("v{}", va), "-".into()]);
                }
                Some((vb, hb)) if ha != hb => {
                    let tag = if kind == "law" { "law_changed" } else { "changed" };
                    rows.push(vec![tag.into(), name.clone(), kind.clone(), format!("v{}", va), format!("v{}", vb)]);
                }
                _ => {}
            }
        }
        for ((name, kind), (vb, _)) in &map_b {
            if !map_a.contains_key(&(name.clone(), kind.clone())) {
                let tag = if kind == "law" { "law_added" } else { "added" };
                rows.push(vec![tag.into(), name.clone(), kind.clone(), "-".into(), format!("v{}", vb)]);
            }
        }
        rows.sort();
        Ok(toon_table("diff", &["change", "name", "kind", "from", "to"], &rows))
    }

    pub fn propose(&self, target_branch: &str, refactor_only: bool) -> Result<String, DirtError> {
        let source_branch = self.current_branch()?;
        if source_branch == target_branch {
            return Err(DirtError::new(
                "InvalidInput",
                format!("source and target branch are both '{}'", target_branch),
                Some("switch to a feature branch before proposing"),
            ));
        }
        let target_head = self.branch_snapshot(target_branch)?;
        let head_snap = self.branch_snapshot(&source_branch)?;

        // Compute lowest common ancestor of source and target for true 3-way merge
        let target_anc: HashSet<Vec<u8>> = self.ancestry_hashes(target_head.clone())?.into_iter().collect();
        let source_anc = self.ancestry_hashes(head_snap.clone())?;
        let base_snap = source_anc
            .into_iter()
            .find(|h| target_anc.contains(h))
            .unwrap_or(target_head);

        let base_map = self.load_bindings(&base_snap)?;
        let head_map = self.load_bindings(&head_snap)?;

        let mut law_changed = false;
        for ((name, kind), (_, h_base)) in &base_map {
            if kind == "law" {
                match head_map.get(&(name.clone(), kind.clone())) {
                    Some((_, h_head)) if h_head == h_base => {}
                    _ => law_changed = true,
                }
            }
        }
        if refactor_only && law_changed {
            return Err(DirtError::new(
                "LawModifiedInRefactor",
                "--refactor proposal cannot modify or delete existing laws",
                Some("drop --refactor or restore the original law definitions"),
            ));
        }

        let ts = now_ms();
        self.conn
            .execute(
                "INSERT INTO proposals (target_branch, base_snapshot, head_snapshot, status, created_at) VALUES (?1, ?2, ?3, 'open', ?4)",
                params![target_branch, base_snap, head_snap, ts],
            )
            .map_err(sql_err)?;
        let pid = self.conn.last_insert_rowid();

        Ok(yaml_kv(&[
            ("proposal", format!("p{}", pid)),
            ("from", source_branch),
            ("to", target_branch.to_string()),
            ("law_changed", law_changed.to_string()),
            ("status", "open".to_string()),
        ]))
    }

    pub fn merge(&self, raw_id: &str, author: &str) -> Result<String, DirtError> {
        let pid = parse_proposal_id(raw_id)?;
        let (target_branch, base_snap, head_snap, status): (String, Vec<u8>, Vec<u8>, String) = self
            .conn
            .query_row(
                "SELECT target_branch, base_snapshot, head_snapshot, status FROM proposals WHERE id = ?1",
                params![pid],
                |r| Ok((r.get(0)?, r.get(1)?, r.get(2)?, r.get(3)?)),
            )
            .optional()
            .map_err(sql_err)?
            .ok_or_else(|| DirtError::new("NotFound", format!("proposal p{} not found", pid), None))?;

        if status != "open" {
            return Err(DirtError::new(
                "Conflict",
                format!("proposal p{} is already '{}'", pid, status),
                None,
            ));
        }

        let target_head = self.branch_snapshot(&target_branch)?;
        let base_map = self.load_bindings(&base_snap)?;
        let head_map = self.load_bindings(&head_snap)?;
        let target_map = self.load_bindings(&target_head)?;

        // Semantic 3-way merge on (name, kind) -> def_hash
        let mut merged = target_map.clone();
        let all_keys: HashSet<(String, String)> = base_map
            .keys()
            .chain(head_map.keys())
            .chain(target_map.keys())
            .cloned()
            .collect();

        let mut conflicts = Vec::new();
        for key in all_keys {
            let b = base_map.get(&key);
            let h = head_map.get(&key);
            let t = target_map.get(&key);

            let head_changed = b.map(|x| &x.1) != h.map(|x| &x.1);
            let target_changed = b.map(|x| &x.1) != t.map(|x| &x.1);

            if head_changed && target_changed && h.map(|x| &x.1) != t.map(|x| &x.1) {
                conflicts.push(format!("{} ({})", key.0, key.1));
            } else if head_changed {
                match h {
                    Some((v, dh)) => {
                        merged.insert(key, (*v, dh.clone()));
                    }
                    None => {
                        merged.remove(&key);
                    }
                }
            }
        }

        if !conflicts.is_empty() {
            conflicts.sort();
            return Err(DirtError::new(
                "MergeConflict",
                format!("conflicting definitions: {}", conflicts.join(", ")),
                Some("rebase or reconcile the conflicting definitions on your branch"),
            ));
        }

        // P0 #1: Re-hash merged snapshot to fixed point so cross-branch dependencies are up to date
        let ts = now_ms();
        let _ = self.propagate_dependents(&mut merged, &[], ts)?;

        // Proof-gated merge on `main`: verify every law & def in the merged snapshot!
        if target_branch == "main" {
            self.verify_bindings_for_merge(&merged, ts)?;
        }

        let snap_seq = self.commit_snapshot_cas(
            &target_branch,
            &target_head,
            Some(&head_snap),
            &merged,
            author,
            &format!("merge p{}", pid),
        )?;

        self.conn
            .execute("UPDATE proposals SET status = 'merged' WHERE id = ?1", params![pid])
            .map_err(sql_err)?;

        Ok(yaml_kv(&[
            ("merged", format!("p{}", pid)),
            ("target", target_branch),
            ("snapshot", format!("s{}", snap_seq)),
            ("status", "merged".to_string()),
        ]))
    }

    pub fn log(&self, branch: Option<&str>) -> Result<String, DirtError> {
        let b = match branch {
            Some(name) => name.to_string(),
            None => self.current_branch()?,
        };
        let mut cursor = Some(self.branch_snapshot(&b)?);
        let mut rows = Vec::new();

        while let Some(hash) = cursor {
            let (seq, parent_a, author, msg, count): (i64, Option<Vec<u8>>, String, String, i64) = self
                .conn
                .query_row(
                    r#"
                    SELECT s.seq_id, s.parent_a, s.author, s.message,
                           (SELECT COUNT(*) FROM snapshot_bindings sb WHERE sb.snapshot_hash = s.hash)
                    FROM snapshots s
                    WHERE s.hash = ?1
                    "#,
                    params![hash],
                    |r| Ok((r.get(0)?, r.get(1)?, r.get(2)?, r.get(3)?, r.get(4)?)),
                )
                .map_err(sql_err)?;

            rows.push(vec![format!("s{}", seq), author, count.to_string(), msg]);
            cursor = parent_a;
        }

        Ok(toon_table("log", &["snapshot", "author", "defs", "message"], &rows))
    }

    pub fn find(
        &self,
        kind: Option<&str>,
        needs: Option<&str>,
        dup: bool,
        complex: bool,
        unproved: bool,
        unused: bool,
    ) -> Result<String, DirtError> {
        let branch = self.current_branch()?;
        let snap = self.branch_snapshot(&branch)?;

        if complex {
            let (items, _) = self.load_current_decls()?;
            let mut scored: Vec<(usize, usize, String, String, usize)> = items
                .iter()
                .map(|(n, k, d)| (d.ast_node_count(), d.max_match_depth(), n.clone(), k.clone(), d.effects().len()))
                .collect();
            scored.sort_by(|a, b| b.0.cmp(&a.0).then(b.1.cmp(&a.1)));
            let rows: Vec<Vec<String>> = scored
                .into_iter()
                .map(|(nodes, depth, n, k, effs)| {
                    vec![n, k, nodes.to_string(), depth.to_string(), effs.to_string()]
                })
                .collect();
            return Ok(toon_table("complexity", &["name", "kind", "ast_nodes", "match_depth", "effects"], &rows));
        }

        if unproved {
            let mut stmt = self
                .conn
                .prepare(
                    r#"
                    SELECT sb.name, sb.version
                    FROM snapshot_bindings sb
                    WHERE sb.snapshot_hash = ?1 AND sb.kind = 'law'
                      AND NOT EXISTS (
                          SELECT 1 FROM verdicts v
                          WHERE v.law_hash = sb.def_hash AND v.kind = 'proof' AND v.status = 'pass'
                      )
                    ORDER BY sb.name ASC
                    "#,
                )
                .map_err(sql_err)?;
            let mut rows = Vec::new();
            let mapped = stmt
                .query_map(params![snap], |r| Ok(vec![r.get::<_, String>(0)?, format!("v{}", r.get::<_, i64>(1)?)]))
                .map_err(sql_err)?;
            for r in mapped {
                rows.push(r.map_err(sql_err)?);
            }
            return Ok(toon_table("unproved", &["name", "ver"], &rows));
        }

        if unused {
            let bindings = self.load_bindings(&snap)?;
            let mut referenced = HashSet::new();
            for (_, (_, h)) in &bindings {
                let mut stmt = self
                    .conn
                    .prepare("SELECT dep_hash FROM def_deps WHERE def_hash = ?1")
                    .map_err(sql_err)?;
                for d in stmt.query_map(params![h], |r| r.get::<_, Vec<u8>>(0)).map_err(sql_err)?.flatten() {
                    referenced.insert(d);
                }
            }
            let mut rows = Vec::new();
            for ((name, k), (ver, h)) in &bindings {
                if matches!(k.as_str(), "law" | "proof" | "host_test") {
                    continue;
                }
                if !referenced.contains(h) {
                    rows.push(vec![name.clone(), k.clone(), format!("v{}", ver)]);
                }
            }
            return Ok(toon_table("unused", &["name", "kind", "ver"], &rows));
        }

        if dup {
            let mut stmt = self
                .conn
                .prepare(
                    r#"
                    SELECT sb.name, d.kind, sb.version, d.seq_id
                    FROM snapshot_bindings sb
                    JOIN defs d ON d.hash = sb.def_hash
                    WHERE sb.snapshot_hash = ?1
                      AND sb.def_hash IN (
                          SELECT def_hash FROM snapshot_bindings
                          WHERE snapshot_hash = ?1
                          GROUP BY def_hash HAVING COUNT(*) > 1
                      )
                    ORDER BY d.seq_id ASC, sb.name ASC
                    "#,
                )
                .map_err(sql_err)?;

            let mapped = stmt
                .query_map(params![snap], |r| {
                    Ok(vec![
                        format!("d{}", r.get::<_, i64>(3)?),
                        r.get::<_, String>(0)?,
                        r.get::<_, String>(1)?,
                        format!("v{}", r.get::<_, i64>(2)?),
                    ])
                })
                .map_err(sql_err)?;

            let mut rows = Vec::new();
            for r in mapped {
                rows.push(r.map_err(sql_err)?);
            }
            return Ok(toon_table("duplicates", &["def_id", "name", "kind", "ver"], &rows));
        }

        let mut stmt = self
            .conn
            .prepare(
                r#"
                SELECT sb.name, d.kind, sb.version, d.effects
                FROM snapshot_bindings sb
                JOIN defs d ON d.hash = sb.def_hash
                WHERE sb.snapshot_hash = ?1
                ORDER BY sb.name ASC
                "#,
            )
            .map_err(sql_err)?;

        let mapped = stmt
            .query_map(params![snap], |r| {
                Ok((
                    r.get::<_, String>(0)?,
                    r.get::<_, String>(1)?,
                    r.get::<_, i64>(2)?,
                    r.get::<_, String>(3)?,
                ))
            })
            .map_err(sql_err)?;

        let mut rows = Vec::new();
        for item in mapped {
            let (name, k, ver, eff) = item.map_err(sql_err)?;
            if let Some(fk) = kind && k != fk {
                continue;
            }
            if let Some(fe) = needs && !eff.split(',').any(|e| e == fe) {
                continue;
            }
            rows.push(vec![name, k, format!("v{}", ver), eff]);
        }
        Ok(toon_table("matches", &["name", "kind", "ver", "effects"], &rows))
    }

    pub fn sql_query(&self, query: &str) -> Result<String, DirtError> {
        let ro_conn = Connection::open_with_flags(&self.path, OpenFlags::SQLITE_OPEN_READ_ONLY)
            .map_err(sql_err)?;
        let mut stmt = ro_conn.prepare(query).map_err(sql_err)?;
        let col_count = stmt.column_count();
        let cols: Vec<String> = (0..col_count)
            .map(|i| stmt.column_name(i).unwrap_or("?").to_string())
            .collect();
        let col_refs: Vec<&str> = cols.iter().map(|s| s.as_str()).collect();

        let mapped = stmt
            .query_map([], |r| {
                let mut row = Vec::with_capacity(col_count);
                for i in 0..col_count {
                    let val = match r.get_ref(i)? {
                        rusqlite::types::ValueRef::Null => "-".to_string(),
                        rusqlite::types::ValueRef::Integer(n) => n.to_string(),
                        rusqlite::types::ValueRef::Real(f) => f.to_string(),
                        rusqlite::types::ValueRef::Text(t) => String::from_utf8_lossy(t).to_string(),
                        rusqlite::types::ValueRef::Blob(b) => format!("blob({}B)", b.len()),
                    };
                    row.push(val);
                }
                Ok(row)
            })
            .map_err(sql_err)?;

        let mut rows = Vec::new();
        for r in mapped {
            rows.push(r.map_err(sql_err)?);
        }
        Ok(toon_table("rows", &col_refs, &rows))
    }

    pub fn dump_ast(&self, spec: &str, kind_filter: Option<&str>) -> Result<String, DirtError> {
        let src = self.cat(spec, kind_filter, false, false)?;
        let decl = parse_decl(&src)?;
        Ok(dump_ast_yaml(&decl))
    }

    pub fn dump_norm(&self, spec: &str, kind_filter: Option<&str>) -> Result<String, DirtError> {
        let src = self.cat(spec, kind_filter, false, false)?;
        let decl = parse_decl(&src)?;
        let branch = self.current_branch()?;
        let snap = self.branch_snapshot(&branch)?;
        let bindings = self.load_bindings(&snap)?;
        let base_name = spec.split('@').next().unwrap_or(spec);
        let mut resolved = BTreeMap::new();
        for ((n, _), (_, h)) in &bindings {
            resolved.insert(n.clone(), h.clone());
            if let Some(leaf) = n.rsplit('.').next() {
                resolved.entry(leaf.to_string()).or_insert_with(|| h.clone());
            }
        }
        Ok(crate::ast::dump_norm_yaml(&decl, &resolved, base_name))
    }

    pub fn dump_ir(&self, name: &str) -> Result<String, DirtError> {
        let (items, _) = self.load_current_decls()?;
        let env = ModuleEnv::from_decls(&items);
        let q = env.resolve_name(name, None);
        let fdecl = env
            .fns
            .get(&q)
            .ok_or_else(|| DirtError::new("NotFound", format!("fn '{}' not found", name), None))?;
        let core = crate::core_ir::elaborate_fn(&q, fdecl, &env)
            .ok_or_else(|| DirtError::new("TypeError", "cannot elaborate non-fn", None))?;
        Ok(format!("{:#?}\n", core))
    }

    pub fn tree(&self, name: &str, kind_filter: Option<&str>, reverse: bool) -> Result<String, DirtError> {
        let branch = self.current_branch()?;
        let snap = self.branch_snapshot(&branch)?;
        let bindings = self.load_bindings(&snap)?;

        let matches: Vec<((String, String), Vec<u8>)> = bindings
            .iter()
            .filter(|((n, k), _)| n == name && kind_filter.is_none_or(|fk| fk == k))
            .map(|(k, (_, h))| (k.clone(), h.clone()))
            .collect();
        if matches.is_empty() {
            return Err(DirtError::new("NotFound", format!("definition '{}' not found", name), None));
        }
        if matches.len() > 1 {
            return Err(DirtError::new("AmbiguousName", format!("'{}' matches multiple kinds", name), Some("pass --kind")));
        }

        let hash_to_names: BTreeMap<Vec<u8>, Vec<(String, String)>> = {
            let mut m: BTreeMap<Vec<u8>, Vec<(String, String)>> = BTreeMap::new();
            for ((n, k), (_, h)) in &bindings {
                m.entry(h.clone()).or_default().push((n.clone(), k.clone()));
            }
            m
        };

        let (_, start_hash) = &matches[0];
        let mut visited = HashSet::new();
        visited.insert(start_hash.clone());
        let mut queue = VecDeque::new();
        queue.push_back((start_hash.clone(), 0usize));
        let mut rows = Vec::new();

        while let Some((cur, depth)) = queue.pop_front() {
            let sql = if reverse {
                "SELECT def_hash FROM def_deps WHERE dep_hash = ?1"
            } else {
                "SELECT dep_hash FROM def_deps WHERE def_hash = ?1"
            };
            let mut stmt = self.conn.prepare(sql).map_err(sql_err)?;
            let next_hashes: Vec<Vec<u8>> = stmt
                .query_map(params![cur], |r| r.get(0))
                .map_err(sql_err)?
                .filter_map(Result::ok)
                .collect();

            for nh in next_hashes {
                if visited.insert(nh.clone()) {
                    if let Some(names) = hash_to_names.get(&nh) {
                        for (n, k) in names {
                            rows.push(vec![(depth + 1).to_string(), n.clone(), k.clone()]);
                        }
                    }
                    queue.push_back((nh, depth + 1));
                }
            }
        }
        rows.sort();
        let label = if reverse { "dependents" } else { "deps" };
        Ok(toon_table(label, &["depth", "name", "kind"], &rows))
    }

    pub fn export_branch(&self, branch: &str, out_dir: &Path) -> Result<String, DirtError> {
        let snap = self.branch_snapshot(branch)?;
        let bindings = self.load_bindings(&snap)?;
        fs::create_dir_all(out_dir)
            .map_err(|e| DirtError::new("IoFailed", e.to_string(), None))?;

        // Topologically sort bindings by def_deps so import reconstructs identical hashes!
        let mut remaining: Vec<((String, String), i64, Vec<u8>)> = bindings
            .iter()
            .map(|(k, (v, h))| (k.clone(), *v, h.clone()))
            .collect();
        let mut emitted_hashes = HashSet::new();
        let mut ordered = Vec::new();

        while !remaining.is_empty() {
            let mut progressed = false;
            let mut next_rem = Vec::new();
            for item in remaining {
                let (_, _, ref h) = item;
                let mut stmt = self
                    .conn
                    .prepare("SELECT dep_hash FROM def_deps WHERE def_hash = ?1")
                    .map_err(sql_err)?;
                let deps: Vec<Vec<u8>> = stmt
                    .query_map(params![h], |r| r.get(0))
                    .map_err(sql_err)?
                    .filter_map(Result::ok)
                    .collect();
                let all_ready = deps.iter().all(|d| emitted_hashes.contains(d) || !bindings.values().any(|(_, bh)| bh == d));
                if all_ready {
                    emitted_hashes.insert(h.clone());
                    ordered.push(item);
                    progressed = true;
                } else {
                    next_rem.push(item);
                }
            }
            if !progressed {
                ordered.extend(next_rem);
                break;
            }
            remaining = next_rem;
        }

        let mut manifest = String::new();
        for ((name, kind), _ver, hash) in &ordered {
            let (src, effs, errs, sig): (String, String, String, String) = self
                .conn
                .query_row(
                    "SELECT source, effects, errors, type_sig FROM defs WHERE hash = ?1",
                    params![hash],
                    |r| Ok((r.get(0)?, r.get(1)?, r.get(2)?, r.get(3)?)),
                )
                .map_err(sql_err)?;

            let rel_path = format!("{}.{}.dirt", name.replace('.', "/"), kind);
            let full_path = out_dir.join(&rel_path);
            if let Some(parent) = full_path.parent() {
                fs::create_dir_all(parent)
                    .map_err(|e| DirtError::new("IoFailed", e.to_string(), None))?;
            }
            let mut body = src;
            if !body.ends_with('\n') {
                body.push('\n');
            }
            fs::write(&full_path, body)
                .map_err(|e| DirtError::new("IoFailed", e.to_string(), None))?;
            manifest.push_str(&format!("{}\t{}\t{}\t{}\t{}\t{}\n", name, kind, rel_path, effs, errs, sig));
        }

        fs::write(out_dir.join("dirt.manifest"), manifest)
            .map_err(|e| DirtError::new("IoFailed", e.to_string(), None))?;

        Ok(yaml_kv(&[
            ("exported", ordered.len().to_string()),
            ("branch", branch.to_string()),
            ("out", out_dir.display().to_string()),
        ]))
    }

    pub fn import_dir(&self, in_dir: &Path, author: &str) -> Result<String, DirtError> {
        let _ = self.ensure_writable_branch()?;
        let manifest_path = in_dir.join("dirt.manifest");
        let manifest = fs::read_to_string(&manifest_path)
            .map_err(|e| DirtError::new("IoFailed", format!("cannot read dirt.manifest: {}", e), None))?;

        let mut count = 0usize;
        for line in manifest.lines() {
            if line.trim().is_empty() {
                continue;
            }
            let parts: Vec<&str> = line.split('\t').collect();
            if parts.len() < 3 {
                return Err(DirtError::new("InvalidInput", format!("malformed manifest line: {}", line), None));
            }
            let name = parts[0];
            let kind = parts[1];
            let rel_path = parts[2];
            let effs = parts.get(3).copied().unwrap_or("");
            let errs = parts.get(4).copied().unwrap_or("");
            let sig = parts.get(5).copied().unwrap_or("");
            let src = fs::read_to_string(in_dir.join(rel_path))
                .map_err(|e| DirtError::new("IoFailed", e.to_string(), None))?;
            self.tee(name, kind, &src, sig, effs, errs, author, "import")?;
            count += 1;
        }
        Ok(yaml_kv(&[
            ("imported", count.to_string()),
            ("from", in_dir.display().to_string()),
        ]))
    }

    pub fn load_current_decls(&self) -> Result<(Vec<(String, String, Decl)>, BTreeMap<(String, String), Vec<u8>>), DirtError> {
        let branch = self.current_branch()?;
        let snap = self.branch_snapshot(&branch)?;
        let bindings = self.load_bindings(&snap)?;
        self.load_decls_from_bindings(&bindings)
    }

    fn load_decls_from_bindings(
        &self,
        bindings: &BTreeMap<(String, String), (i64, Vec<u8>)>,
    ) -> Result<(Vec<(String, String, Decl)>, BTreeMap<(String, String), Vec<u8>>), DirtError> {
        let mut items = Vec::new();
        let mut hashes = BTreeMap::new();
        for ((name, kind), (_, h)) in bindings {
            let src: String = self
                .conn
                .query_row("SELECT source FROM defs WHERE hash = ?1", params![h], |r| r.get(0))
                .map_err(sql_err)?;
            let decl = parse_decl(&src)?;
            items.push((name.clone(), kind.clone(), decl));
            hashes.insert((name.clone(), kind.clone()), h.clone());
        }
        Ok((items, hashes))
    }

    fn verify_bindings_for_merge(
        &self,
        bindings: &BTreeMap<(String, String), (i64, Vec<u8>)>,
        ts: i64,
    ) -> Result<(), DirtError> {
        let (items, hashes) = self.load_decls_from_bindings(bindings)?;
        let env = ModuleEnv::from_decls(&items);
        for (qual, kind, decl) in &items {
            if decl.kind_str() != kind {
                return Err(DirtError::new(
                    "KindMismatch",
                    format!("binding '{}' has kind '{}' but parses as '{}'", qual, kind, decl.kind_str()),
                    None,
                ));
            }
            let holes = check_decl(qual, decl, &env)?;
            if !holes.is_empty() {
                return Err(DirtError::new(
                    "MergeBlockedByHole",
                    format!("cannot merge '{}' with unresolved ?hole into main", qual),
                    None,
                ));
            }
            if matches!(decl, Decl::Law { .. }) {
                let def_hash = hashes.get(&(qual.clone(), kind.clone())).unwrap();
                let proof_hash = hashes.get(&(qual.clone(), "proof".to_string())).cloned().unwrap_or_default();
                let cached: Option<String> = self
                    .conn
                    .query_row(
                        "SELECT status FROM verdicts WHERE law_hash = ?1 AND proof_hash = ?2 AND checker_version = ?3 AND kind = 'proof'",
                        params![def_hash, proof_hash, CHECKER_VERSION],
                        |r| r.get(0),
                    )
                    .optional()
                    .map_err(sql_err)?;
                if cached.as_deref() == Some("pass") {
                    continue;
                }
                let outcome = prove_law(qual, decl, &env)?;
                let (st, pr, dt): (&str, String, String) = match outcome {
                    ProofOutcome::ProvedZ3 => ("pass", "z3".into(), String::new()),
                    ProofOutcome::ProvedUnder(layer) => ("pass", format!("proved_under({})", layer), String::new()),
                    ProofOutcome::ProvedManual => ("pass", "manual".into(), String::new()),
                    ProofOutcome::Falsified(m) => ("fail", "z3".into(), m),
                    ProofOutcome::Timeout => ("timeout", "z3".into(), "timeout".into()),
                };
                self.conn
                    .execute(
                        "INSERT OR REPLACE INTO verdicts (law_hash, proof_hash, checker_version, kind, prover, status, detail, checked_at) VALUES (?1, ?2, ?3, 'proof', ?4, ?5, ?6, ?7)",
                        params![def_hash, proof_hash, CHECKER_VERSION, pr, st, dt, ts],
                    )
                    .map_err(sql_err)?;
                if st != "pass" {
                    return Err(DirtError::new(
                        "MergeBlockedByProof",
                        format!("cannot merge into main: law '{}' failed ({})", qual, dt),
                        None,
                    ));
                }
            }
        }
        Ok(())
    }

    pub fn check(&self, target: Option<&str>, mutate: bool) -> Result<String, DirtError> {
        let (items, hashes) = self.load_current_decls()?;
        let env = ModuleEnv::from_decls(&items);
        let ts = now_ms();

        let mut rows = Vec::new();
        let mut hole_notes = String::new();
        let mut failed: Option<DirtError> = None;

        for (qual, kind, decl) in &items {
            if let Some(t) = target && qual != t {
                continue;
            }
            let def_hash = hashes.get(&(qual.clone(), kind.clone())).unwrap();

            // 1. Type, exhaustiveness, termination, affine, and error checks
            let holes = match check_decl(qual, decl, &env) {
                Ok(h) => h,
                Err(e) => return Err(e),
            };
            if !holes.is_empty() {
                for h in &holes {
                    hole_notes.push_str(&format!(
                        "hole: ?{}\nin: {}\nexpected: {}\n",
                        h.hole_name, qual, h.expected_type
                    ));
                    for (vn, vt) in &h.scope {
                        hole_notes.push_str(&format!("  {}: {}\n", vn, vt));
                    }
                }
                rows.push(vec![qual.clone(), kind.clone(), "hole".into(), "-".into()]);
                continue;
            }

            if kind == "law" {
                let proof_hash = hashes
                    .get(&(qual.clone(), "proof".to_string()))
                    .cloned()
                    .unwrap_or_default();

                // Check verdict cache first (Axiom A9)
                let cached: Option<(String, String, String)> = self
                    .conn
                    .query_row(
                        "SELECT status, prover, detail FROM verdicts WHERE law_hash = ?1 AND proof_hash = ?2 AND checker_version = ?3 AND kind = 'proof'",
                        params![def_hash, proof_hash, CHECKER_VERSION],
                        |r| Ok((r.get(0)?, r.get(1)?, r.get(2)?)),
                    )
                    .optional()
                    .map_err(sql_err)?;

                let (status, prover, detail) = if let Some((st, pr, dt)) = cached {
                    (st, format!("{}:cached", pr), dt)
                } else {
                    let outcome = prove_law(qual, decl, &env)?;
                    let (st, pr, dt) = match outcome {
                        ProofOutcome::ProvedZ3 => ("pass".into(), "z3".into(), String::new()),
                        ProofOutcome::ProvedUnder(layer) => ("pass".into(), format!("proved_under({})", layer), String::new()),
                        ProofOutcome::ProvedManual => ("pass".into(), "manual".into(), String::new()),
                        ProofOutcome::Falsified(model) => ("fail".into(), "z3".into(), model),
                        ProofOutcome::Timeout => ("timeout".into(), "z3".into(), "z3 timeout (1s)".into()),
                    };
                    self.conn
                        .execute(
                            "INSERT OR REPLACE INTO verdicts (law_hash, proof_hash, checker_version, kind, prover, status, detail, checked_at) VALUES (?1, ?2, ?3, 'proof', ?4, ?5, ?6, ?7)",
                            params![def_hash, proof_hash, CHECKER_VERSION, pr, st, dt, ts],
                        )
                        .map_err(sql_err)?;
                    (st, pr, dt)
                };

                rows.push(vec![qual.clone(), kind.clone(), status.clone(), prover]);
                if status != "pass" && failed.is_none() {
                    let code = if status == "timeout" { "ProofTimeout" } else { "LawFalsified" };
                    failed = Some(DirtError::new(
                        code,
                        format!("law '{}' failed: {}", qual, detail),
                        Some("inspect counterexample or add a manual proof"),
                    ));
                }
            } else {
                rows.push(vec![qual.clone(), kind.clone(), "pass".into(), "type".into()]);
            }
        }

        if let Some(err) = failed {
            return Err(err);
        }

        if mutate {
            for (qual, kind, _) in &items {
                if kind != "fn" {
                    continue;
                }
                if let Some(t) = target && qual != t {
                    continue;
                }
                let rep = run_mutation_gate(qual, &env)?;
                if rep.total_mutants > 0 {
                    let st = if rep.survived.is_empty() { "pass" } else { "fail" };
                    rows.push(vec![
                        qual.clone(),
                        "mutation".into(),
                        st.into(),
                        format!("{}/{}", rep.killed, rep.total_mutants),
                    ]);
                    if !rep.survived.is_empty() {
                        return Err(DirtError::new(
                            "WeakLaw",
                            format!(
                                "fn '{}' had {} surviving mutant(s): {}",
                                qual,
                                rep.survived.len(),
                                rep.survived.join(", ")
                            ),
                            Some("strengthen laws so every mutant is falsified"),
                        ));
                    }
                }
            }
        }

        let mut out = toon_table("check", &["name", "kind", "status", "prover"], &rows);
        if !hole_notes.is_empty() {
            out.push('\n');
            out.push_str(&hole_notes);
        }
        Ok(out)
    }

    pub fn eval(&self, expr_src: &str) -> Result<String, DirtError> {
        let (items, _) = self.load_current_decls()?;
        let env = ModuleEnv::from_decls(&items);
        let wrapper = format!("fn eval_entry() -> Unit {{ {} }}", expr_src);
        let decl = parse_decl(&wrapper)?;
        let Decl::Fn { body, .. } = decl else { unreachable!() };
        let val = eval_expr(&body, &std::collections::HashMap::new(), &env, None, "eval_entry", 0)?;
        Ok(format!("{}\n", val.display()))
    }

    pub fn dump_c(&self) -> Result<String, DirtError> {
        let (items, _) = self.load_current_decls()?;
        let env = ModuleEnv::from_decls(&items);
        emit_c(&env)
    }

    pub fn tee_batch(
        &self,
        ns: &str,
        batch_source: &str,
        author: &str,
        message: &str,
    ) -> Result<String, DirtError> {
        let branch = self.ensure_writable_branch()?;
        reject_comments(batch_source)?;

        // P1 #7: Validate and stage the ENTIRE batch before committing in one atomic CAS snapshot!
        let decls = parse_decls(batch_source)?;
        let chunks = split_decl_sources(batch_source, decls.len());
        if chunks.len() != decls.len() {
            return Err(DirtError::new(
                "ParseError",
                format!("batch source split mismatch: {} decls vs {} chunks", decls.len(), chunks.len()),
                None,
            ));
        }

        let mut staged: Vec<(String, String, Decl, String)> = Vec::with_capacity(decls.len());
        for (decl, chunk) in decls.into_iter().zip(chunks.into_iter()) {
            let trimmed = chunk.trim().to_string();
            let reparsed = parse_decl(&trimmed)?;
            let kind = reparsed.kind_str().to_string();
            if reparsed.kind_str() != decl.kind_str() {
                return Err(DirtError::new("ParseError", "batch declaration chunk mismatch", None));
            }
            let qual = if ns.is_empty() {
                reparsed.leaf_name().to_string()
            } else {
                format!("{}.{}", ns, reparsed.leaf_name())
            };
            validate_def_name(&qual, &kind)?;
            validate_decl_semantics(&reparsed)?;
            staged.push((qual, kind, reparsed, trimmed));
        }

        let parent_hash = self.branch_snapshot(&branch)?;
        let mut bindings = self.load_bindings(&parent_hash)?;
        let ts = now_ms();
        let mut rows = Vec::new();
        let mut any_changed = false;

        for (qual, kind, decl, src) in &staged {
            let refs = collect_external_refs(decl, qual);
            let (resolved, dep_hashes) = Self::resolve_refs_on_bindings(&bindings, qual, &refs)?;
            let (ast_blob, def_hash) = encode_canonical_decl(decl, &resolved);
            let final_sig = decl.type_sig();
            let canon_effects = canonicalize_csv(&decl.effects().join(","));

            self.conn
                .execute(
                    "INSERT OR IGNORE INTO defs (hash, kind, ast, source, type_sig, effects, errors, created_at) VALUES (?1, ?2, ?3, ?4, ?5, ?6, '', ?7)",
                    params![def_hash, kind, ast_blob, src, final_sig, canon_effects, ts],
                )
                .map_err(sql_err)?;
            for dep in &dep_hashes {
                self.conn
                    .execute(
                        "INSERT OR IGNORE INTO def_deps (def_hash, dep_hash) VALUES (?1, ?2)",
                        params![def_hash, dep],
                    )
                    .map_err(sql_err)?;
            }

            let key = (qual.clone(), kind.clone());
            let (new_ver, changed) = match bindings.get(&key) {
                Some((old_ver, old_hash)) if old_hash == &def_hash => (*old_ver, false),
                Some((old_ver, _)) => (*old_ver + 1, true),
                None => (1, true),
            };
            if changed {
                bindings.insert(key, (new_ver, def_hash));
                any_changed = true;
            }
            rows.push(vec![qual.clone(), kind.clone(), "ok".to_string()]);
        }

        if any_changed {
            let _ = self.propagate_dependents(&mut bindings, &[], ts)?;
            let _ = self.commit_snapshot_cas(&branch, &parent_hash, None, &bindings, author, message)?;
        }
        Ok(toon_table("batch_tee", &["name", "kind", "status"], &rows))
    }

    pub fn build(&self, target: &str, out_path: &Path) -> Result<String, DirtError> {
        // Must pass typecheck + proofs before building!
        let _ = self.check(None, false)?;
        let (items, _) = self.load_current_decls()?;
        let env = ModuleEnv::from_decls(&items);
        let c_src = crate::codegen::emit_c_for_target(&env, target)?;
        let bytes = compile_c(&c_src, target, out_path)?;
        Ok(yaml_kv(&[
            ("status", "built".to_string()),
            ("target", target.to_string()),
            ("out", out_path.display().to_string()),
            ("bytes", bytes.to_string()),
        ]))
    }

    pub fn bundle_branch(&self, branch: &str, out_path: &Path) -> Result<String, DirtError> {
        let snap = self.branch_snapshot(branch)?;
        let bindings = self.load_bindings(&snap)?;
        let mut seen_hashes = HashSet::new();
        let mut queue = VecDeque::new();
        let mut bundle_bindings = Vec::new();

        for ((name, kind), (ver, h)) in &bindings {
            bundle_bindings.push(BundleBinding {
                name: name.clone(),
                kind: kind.clone(),
                version: *ver,
                def_hash: h.clone(),
            });
            if seen_hashes.insert(h.clone()) {
                queue.push_back(h.clone());
            }
        }

        let mut defs = Vec::new();
        let mut deps = Vec::new();
        while let Some(h) = queue.pop_front() {
            let (kind, ast, source, type_sig, effects, errors): (String, Vec<u8>, String, String, String, String) = self
                .conn
                .query_row(
                    "SELECT kind, ast, source, type_sig, effects, errors FROM defs WHERE hash = ?1",
                    params![h],
                    |r| Ok((r.get(0)?, r.get(1)?, r.get(2)?, r.get(3)?, r.get(4)?, r.get(5)?)),
                )
                .map_err(sql_err)?;
            defs.push(BundleDef {
                hash: h.clone(),
                kind,
                ast,
                source,
                type_sig,
                effects,
                errors,
            });
            let mut stmt = self
                .conn
                .prepare("SELECT dep_hash FROM def_deps WHERE def_hash = ?1")
                .map_err(sql_err)?;
            let nexts: Vec<Vec<u8>> = stmt
                .query_map(params![h], |r| r.get(0))
                .map_err(sql_err)?
                .filter_map(Result::ok)
                .collect();
            for dh in nexts {
                deps.push((h.clone(), dh.clone()));
                if seen_hashes.insert(dh.clone()) {
                    queue.push_back(dh);
                }
            }
        }

        let b = Bundle {
            branch: branch.to_string(),
            defs,
            deps,
            bindings: bundle_bindings,
        };
        let bytes = write_bundle(out_path, &b)?;
        Ok(yaml_kv(&[
            ("bundled", b.defs.len().to_string()),
            ("branch", branch.to_string()),
            ("out", out_path.display().to_string()),
            ("bytes", bytes.to_string()),
        ]))
    }

    pub fn pull_bundle(&self, in_path: &Path, target_branch: Option<&str>, author: &str) -> Result<String, DirtError> {
        let bundle = read_bundle(in_path)?;
        let branch = target_branch
            .map(|s| s.to_string())
            .unwrap_or_else(|| format!("pull/{}", bundle.branch));
        // P0 #3: NEVER allow `pull` to overwrite protected `main` directly!
        if branch == "main" {
            return Err(DirtError::new(
                "BranchProtected",
                "cannot pull bundle directly onto protected branch 'main'",
                Some("pull onto a feature branch, then run `dirt propose --to main` and `dirt merge`"),
            ));
        }

        // P0 #4: Validate every binding, source, kind, AST, and canonical hash BEFORE writing anything!
        let mut defs_by_hash: BTreeMap<Vec<u8>, &BundleDef> = BTreeMap::new();
        for d in &bundle.defs {
            defs_by_hash.insert(d.hash.clone(), d);
        }
        let mut map: BTreeMap<(String, String), (i64, Vec<u8>)> = BTreeMap::new();
        for b in &bundle.bindings {
            validate_def_name(&b.name, &b.kind)?;
            let key = (b.name.clone(), b.kind.clone());
            if map.contains_key(&key) {
                return Err(DirtError::new(
                    "CorruptedBundle",
                    format!("duplicate binding ({}, {}) in bundle", b.name, b.kind),
                    None,
                ));
            }
            if !defs_by_hash.contains_key(&b.def_hash) {
                return Err(DirtError::new(
                    "CorruptedBundle",
                    format!("binding '{}' references missing def hash", b.name),
                    None,
                ));
            }
            map.insert(key, (b.version, b.def_hash.clone()));
        }

        // Reparse every bound definition's source and verify AST + kind + hash agreement!
        for ((name, kind), (_, expected_hash)) in &map {
            let d = defs_by_hash.get(expected_hash).unwrap();
            if d.kind != *kind {
                return Err(DirtError::new(
                    "CorruptedBundle",
                    format!("bundle def '{}' kind '{}' != binding kind '{}'", name, d.kind, kind),
                    None,
                ));
            }
            reject_comments(&d.source)?;
            let decl = parse_decl(&d.source)?;
            if decl.kind_str() != *kind {
                return Err(DirtError::new(
                    "CorruptedBundle",
                    format!("bundle source for '{}' parses as '{}', not '{}'", name, decl.kind_str(), kind),
                    None,
                ));
            }
            validate_decl_semantics(&decl)?;
            let refs = collect_external_refs(&decl, name);
            let (resolved, _) = Self::resolve_refs_on_bindings(&map, name, &refs)?;
            let (canon_ast, canon_hash) = encode_canonical_decl(&decl, &resolved);
            if canon_ast != d.ast || canon_hash != d.hash || canon_hash != *expected_hash {
                return Err(DirtError::new(
                    "CorruptedBundle",
                    format!("bundle integrity mismatch for '{}': source does not match canonical AST/hash", name),
                    None,
                ));
            }
        }

        let ts = now_ms();
        for d in &bundle.defs {
            self.conn
                .execute(
                    "INSERT OR IGNORE INTO defs (hash, kind, ast, source, type_sig, effects, errors, created_at) VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8)",
                    params![d.hash, d.kind, d.ast, d.source, d.type_sig, d.effects, d.errors, ts],
                )
                .map_err(sql_err)?;
        }
        for (a, b) in &bundle.deps {
            self.conn
                .execute(
                    "INSERT OR IGNORE INTO def_deps (def_hash, dep_hash) VALUES (?1, ?2)",
                    params![a, b],
                )
                .map_err(sql_err)?;
        }

        if self.branch_snapshot(&branch).is_err() {
            let main_snap = self.branch_snapshot("main")?;
            self.conn
                .execute(
                    "INSERT INTO branches (name, snapshot_hash) VALUES (?1, ?2)",
                    params![branch, main_snap],
                )
                .map_err(sql_err)?;
        }
        let head = self.branch_snapshot(&branch)?;
        let seq = self.commit_snapshot_cas(&branch, &head, None, &map, author, "pull bundle")?;
        Ok(yaml_kv(&[
            ("pulled_defs", bundle.defs.len().to_string()),
            ("branch", branch),
            ("snapshot", format!("s{}", seq)),
        ]))
    }

    pub fn diff_run(&self, branch_a: &str, branch_b: &str, expr_src: &str) -> Result<String, DirtError> {
        let eval_on = |b: &str| -> Result<String, DirtError> {
            let snap = self.branch_snapshot(b)?;
            let bindings = self.load_bindings(&snap)?;
            let mut items = Vec::new();
            for ((name, kind), (_, h)) in bindings {
                if matches!(kind.as_str(), "fn" | "struct" | "enum" | "error" | "law" | "proof") {
                    let src: String = self
                        .conn
                        .query_row("SELECT source FROM defs WHERE hash = ?1", params![h], |r| r.get(0))
                        .map_err(sql_err)?;
                    items.push((name, kind, parse_decl(&src)?));
                }
            }
            let env = ModuleEnv::from_decls(&items);
            let wrapper = format!("fn eval_entry() -> Unit {{ {} }}", expr_src);
            let Decl::Fn { body, .. } = parse_decl(&wrapper)? else { unreachable!() };
            let val = eval_expr(&body, &std::collections::HashMap::new(), &env, None, "eval_entry", 0)?;
            Ok(val.display())
        };

        let va = eval_on(branch_a)?;
        let vb = eval_on(branch_b)?;
        let eq = va == vb;
        Ok(yaml_kv(&[
            ("equivalent", eq.to_string()),
            (branch_a, va),
            (branch_b, vb),
        ]))
    }

    pub fn run_host_tests(&self, replay_token: Option<&str>, trials: u64) -> Result<String, DirtError> {
        let (items, _) = self.load_current_decls()?;
        let env = ModuleEnv::from_decls(&items);

        let seeds: Vec<u64> = if let Some(tok) = replay_token {
            let hex = tok.strip_prefix("bt1_").ok_or_else(|| {
                DirtError::new("InvalidInput", format!("invalid replay token '{}'", tok), Some("expected bt1_<hex>"))
            })?;
            let s = u64::from_str_radix(hex, 16)
                .map_err(|_| DirtError::new("InvalidInput", "invalid hex seed in bt1_ token", None))?;
            vec![s]
        } else {
            (0..trials).collect()
        };

        let mut rows = Vec::new();
        for (qual, decl) in &env.host_tests {
            let Decl::HostTest { params, body, .. } = decl else { continue };
            let ns = qual.rsplit_once('.').map(|(p, _)| p);
            for &seed in &seeds {
                let mut ctx = EvalCtx::new(false, seed);
                let mut locals = std::collections::HashMap::new();
                for p in params {
                    locals.insert(p.name.clone(), Value::Tape(seed));
                }
                if let Err(e) = eval_expr_ctx(body, &locals, &env, ns, qual, 0, &mut ctx) {
                    return Err(DirtError::new(
                        "HostTestFailed",
                        format!("{} failed: {} (replay: bt1_{:x})", qual, e.detail, seed),
                        Some(&format!("dirt test --replay bt1_{:x}", seed)),
                    ));
                }
            }
            rows.push(vec![qual.clone(), "pass".into(), format!("{} trials", seeds.len())]);
        }
        Ok(toon_table("host_tests", &["name", "status", "trials"], &rows))
    }

    pub fn errors_tree(&self, name: &str) -> Result<String, DirtError> {
        let (items, _) = self.load_current_decls()?;
        let env = ModuleEnv::from_decls(&items);
        let q = env.resolve_name(name, None);
        let fdecl = env.fns.get(&q).ok_or_else(|| {
            DirtError::new("NotFound", format!("fn '{}' not found", name), None)
        })?;
        let Decl::Fn { ret, .. } = fdecl else { unreachable!() };
        let ns = q.rsplit_once('.').map(|(p, _)| p);
        let mut rows = Vec::new();
        if let TypeExpr::Named { name: rname, args } = ret && rname == "Result" && args.len() == 2 {
            let mut stack = vec![args[1].clone()];
            let mut seen = HashSet::new();
            while let Some(ty) = stack.pop() {
                match ty {
                    TypeExpr::Named { name: en, .. } => {
                        let eq = env.resolve_name(&en, ns);
                        if seen.insert(eq.clone())
                            && let Some((root, fields)) = env.errors.get(&eq)
                        {
                            let fs: Vec<String> = fields.iter().map(|(f, t)| format!("{}:{}", f, fmt_type(t))).collect();
                            rows.push(vec![eq, root.clone(), fs.join(" ")]);
                            for (_, fty) in fields {
                                if env.is_error_type(fty, ns) {
                                    stack.push(fty.clone());
                                }
                            }
                        }
                    }
                    TypeExpr::ErrorUnion(us) => {
                        for u in us {
                            stack.push(u);
                        }
                    }
                }
            }
        }
        Ok(toon_table("errors", &["error", "root_kind", "fields"], &rows))
    }

    pub fn trace_expr(&self, expr_src: &str) -> Result<String, DirtError> {
        let (items, _) = self.load_current_decls()?;
        let env = ModuleEnv::from_decls(&items);
        let wrapper = format!("fn eval_entry() -> Unit {{ {} }}", expr_src);
        let Decl::Fn { body, .. } = parse_decl(&wrapper)? else { unreachable!() };
        let mut ctx = EvalCtx::new(true, 0);
        let val = eval_expr_ctx(&body, &std::collections::HashMap::new(), &env, None, "eval_entry", 0, &mut ctx)?;
        let rows: Vec<Vec<String>> = ctx
            .trace
            .into_iter()
            .map(|t| vec![t.step.to_string(), t.def_name, t.node_id.to_string(), t.result])
            .collect();
        let mut out = toon_table("trace", &["step", "def", "node", "result"], &rows);
        out.push_str(&format!("final: {}\n", val.display()));
        Ok(out)
    }

    pub fn record_run(&self, expr_src: &str, out_path: &Path) -> Result<String, DirtError> {
        let branch = self.current_branch()?;
        let snap = self.branch_snapshot(&branch)?;
        let (items, _) = self.load_current_decls()?;
        let env = ModuleEnv::from_decls(&items);
        let wrapper = format!("fn eval_entry() -> Unit {{ {} }}", expr_src);
        let Decl::Fn { body, .. } = parse_decl(&wrapper)? else { unreachable!() };
        // P1 #8: Reject recording expressions that construct @secret structs or return/emit secrets!
        if expr_uses_secret_ctor(&body, &env) {
            return Err(DirtError::new(
                "SecretRecordingForbidden",
                "cannot record expression containing @secret literals into plaintext replay file",
                None,
            ));
        }
        let mut ctx = EvalCtx::new(false, 0);
        let val = eval_expr_ctx(&body, &std::collections::HashMap::new(), &env, None, "eval_entry", 0, &mut ctx)?;
        if val.is_secret() || ctx.recorded_effects.iter().any(|(_, _, r)| r == "SECRET") {
            return Err(DirtError::new(
                "SecretRecordingForbidden",
                "cannot record execution producing or consuming @secret values",
                None,
            ));
        }

        let mut bundle = String::new();
        bundle.push_str(&format!("snapshot: {}\n", hex_encode(&snap)));
        bundle.push_str(&format!("expr: {}\n", expr_src));
        for (callee, args, res) in &ctx.recorded_effects {
            bundle.push_str(&format!("effect: {} | {} => {}\n", callee, args.join(","), res));
        }
        fs::write(out_path, bundle).map_err(|e| DirtError::new("IoFailed", e.to_string(), None))?;
        Ok(yaml_kv(&[
            ("recorded", out_path.display().to_string()),
            ("effects", ctx.recorded_effects.len().to_string()),
            ("result", val.display()),
        ]))
    }

    pub fn replay_run(&self, in_path: &Path) -> Result<String, DirtError> {
        let text = fs::read_to_string(in_path).map_err(|e| DirtError::new("IoFailed", e.to_string(), None))?;
        let mut snap_hex = String::new();
        let mut expr_src = String::new();
        let mut recorded: VecDeque<(String, Vec<String>, String)> = VecDeque::new();
        for line in text.lines() {
            if let Some(rest) = line.strip_prefix("snapshot: ") {
                snap_hex = rest.trim().to_string();
            } else if let Some(rest) = line.strip_prefix("expr: ") {
                expr_src = rest.trim().to_string();
            } else if let Some(rest) = line.strip_prefix("effect: ") {
                let Some((lhs, res)) = rest.split_once(" => ") else {
                    return Err(DirtError::new("ReplayCorrupted", "malformed effect line in replay", None));
                };
                let Some((op, args_s)) = lhs.split_once(" | ") else {
                    return Err(DirtError::new("ReplayCorrupted", "missing op|args in replay effect line", None));
                };
                let args: Vec<String> = if args_s.trim().is_empty() {
                    Vec::new()
                } else {
                    args_s.split(',').map(|s| s.trim().to_string()).collect()
                };
                recorded.push_back((op.trim().to_string(), args, res.trim().to_string()));
            }
        }
        // P1 #9: Validate 32-byte snapshot hash AND verify snapshot exists in DB!
        if snap_hex.len() != 64 {
            return Err(DirtError::new("ReplayCorrupted", "invalid snapshot hash length in replay", None));
        }
        let mut snap_bytes = Vec::with_capacity(32);
        for i in (0..64).step_by(2) {
            let b = u8::from_str_radix(&snap_hex[i..i + 2], 16)
                .map_err(|_| DirtError::new("ReplayCorrupted", "invalid hex in snapshot hash", None))?;
            snap_bytes.push(b);
        }
        let snap_exists: i64 = self
            .conn
            .query_row("SELECT COUNT(*) FROM snapshots WHERE hash = ?1", params![snap_bytes], |r| r.get(0))
            .map_err(sql_err)?;
        if snap_exists == 0 {
            return Err(DirtError::new("NotFound", "replay snapshot does not exist in this database", None));
        }

        let bindings = self.load_bindings(&snap_bytes)?;
        let (items, _) = self.load_decls_from_bindings(&bindings)?;
        let env = ModuleEnv::from_decls(&items);
        let wrapper = format!("fn eval_entry() -> Unit {{ {} }}", expr_src);
        let Decl::Fn { body, .. } = parse_decl(&wrapper)? else { unreachable!() };
        let mut ctx = EvalCtx::new(false, 0);
        ctx.replay_effects = Some(recorded);
        let val = eval_expr_ctx(&body, &std::collections::HashMap::new(), &env, None, "eval_entry", 0, &mut ctx)?;
        // P1 #9: Require exact consumption of all recorded events!
        if let Some(left) = ctx.replay_effects
            && !left.is_empty()
        {
            return Err(DirtError::new(
                "ReplayDiverged",
                format!("replay finished with {} unconsumed recorded effect(s)", left.len()),
                None,
            ));
        }
        Ok(yaml_kv(&[
            ("replayed", in_path.display().to_string()),
            ("result", val.display()),
        ]))
    }

    /// Stage 3.3: PR review summary highlighting `law_changed` + verification status.
    pub fn diff_pr(&self, branch_a: &str, branch_b: &str) -> Result<String, DirtError> {
        let raw_diff = self.diff(branch_a, branch_b)?;
        let law_changes = raw_diff
            .lines()
            .filter(|l| l.contains("law_changed") || l.contains("law_added") || l.contains("law_removed"))
            .count();
        let mut out = String::new();
        out.push_str(&format!("pr_summary: {} -> {}\n", branch_a, branch_b));
        out.push_str(&format!("law_changes: {}\n", law_changes));
        out.push_str(&raw_diff);
        Ok(out)
    }

    /// Stage 3.3: Multi-agent DB synchronization (syncs content-addressed defs, deps, verdicts, and non-main branches).
    pub fn sync_remote(&self, remote_path: &Path, author: &str) -> Result<String, DirtError> {
        let remote = DirtDb::open(remote_path)?;
        let mut defs_synced = 0usize;
        let mut branches_synced = 0usize;

        // 1. Sync immutable content-addressed `defs`
        {
            let mut stmt = remote
                .conn
                .prepare("SELECT hash, kind, ast, source, type_sig, effects, errors, created_at FROM defs")
                .map_err(sql_err)?;
            let rows = stmt
                .query_map([], |r| {
                    Ok((
                        r.get::<_, Vec<u8>>(0)?,
                        r.get::<_, String>(1)?,
                        r.get::<_, Vec<u8>>(2)?,
                        r.get::<_, String>(3)?,
                        r.get::<_, String>(4)?,
                        r.get::<_, String>(5)?,
                        r.get::<_, String>(6)?,
                        r.get::<_, i64>(7)?,
                    ))
                })
                .map_err(sql_err)?;
            for row in rows.flatten() {
                let n = self
                    .conn
                    .execute(
                        "INSERT OR IGNORE INTO defs (hash, kind, ast, source, type_sig, effects, errors, created_at) VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8)",
                        params![row.0, row.1, row.2, row.3, row.4, row.5, row.6, row.7],
                    )
                    .map_err(sql_err)?;
                defs_synced += n;
            }
        }

        // 2. Sync `def_deps`
        {
            let mut stmt = remote
                .conn
                .prepare("SELECT def_hash, dep_hash FROM def_deps")
                .map_err(sql_err)?;
            let rows = stmt
                .query_map([], |r| Ok((r.get::<_, Vec<u8>>(0)?, r.get::<_, Vec<u8>>(1)?)))
                .map_err(sql_err)?;
            for (a, b) in rows.flatten() {
                let _ = self
                    .conn
                    .execute(
                        "INSERT OR IGNORE INTO def_deps (def_hash, dep_hash) VALUES (?1, ?2)",
                        params![a, b],
                    )
                    .map_err(sql_err)?;
            }
        }

        // P0 #4: Do NOT import untrusted remote `verdicts`! Local `check`/`merge` MUST verify independently.
        let verdicts_synced = 0usize;

        // 4. Sync non-main remote branches under `remote/<branch>` (never overwrites local protected `main`!)
        {
            let mut stmt = remote
                .conn
                .prepare("SELECT name, snapshot_hash FROM branches WHERE name != 'main'")
                .map_err(sql_err)?;
            let branches: Vec<(String, Vec<u8>)> = stmt
                .query_map([], |r| Ok((r.get(0)?, r.get(1)?)))
                .map_err(sql_err)?
                .flatten()
                .collect();
            for (bname, rsnap) in branches {
                let rbindings = remote.load_bindings(&rsnap)?;
                let local_bname = format!("remote/{}", bname);
                if self.branch_snapshot(&local_bname).is_err() {
                    let main_snap = self.branch_snapshot("main")?;
                    self.conn
                        .execute(
                            "INSERT INTO branches (name, snapshot_hash) VALUES (?1, ?2)",
                            params![local_bname, main_snap],
                        )
                        .map_err(sql_err)?;
                }
                let head = self.branch_snapshot(&local_bname)?;
                let _ = self.commit_snapshot_cas(&local_bname, &head, None, &rbindings, author, "sync remote")?;
                branches_synced += 1;
            }
        }

        Ok(yaml_kv(&[
            ("synced_defs", defs_synced.to_string()),
            ("synced_verdicts", verdicts_synced.to_string()),
            ("synced_branches", branches_synced.to_string()),
        ]))
    }
}

fn expr_uses_secret_ctor(expr: &crate::ast::Expr, env: &ModuleEnv) -> bool {
    use crate::ast::ExprKind;
    match &expr.kind {
        ExprKind::Ctor { ty, fields, .. } => {
            let q = env.resolve_name(ty, None);
            env.secret_structs.contains(&q) || fields.iter().any(|(_, e)| expr_uses_secret_ctor(e, env))
        }
        ExprKind::BinOp { lhs, rhs, .. } => expr_uses_secret_ctor(lhs, env) || expr_uses_secret_ctor(rhs, env),
        ExprKind::MethodCall { recv, args, .. } => {
            expr_uses_secret_ctor(recv, env) || args.iter().any(|a| expr_uses_secret_ctor(a, env))
        }
        ExprKind::Call { args, .. } => args.iter().any(|a| expr_uses_secret_ctor(a, env)),
        ExprKind::FieldAccess { base, .. } | ExprKind::Try(base) => expr_uses_secret_ctor(base, env),
        ExprKind::Let { value, body, .. } => expr_uses_secret_ctor(value, env) || expr_uses_secret_ctor(body, env),
        ExprKind::Match { scrutinee, arms } => {
            expr_uses_secret_ctor(scrutinee, env) || arms.iter().any(|a| expr_uses_secret_ctor(&a.body, env))
        }
        ExprKind::Provide { body, .. } => expr_uses_secret_ctor(body, env),
        ExprKind::Assert { cond, rest } => expr_uses_secret_ctor(cond, env) || expr_uses_secret_ctor(rest, env),
        _ => false,
    }
}
