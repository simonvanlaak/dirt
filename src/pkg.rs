use std::collections::BTreeSet;
use std::fs;
use std::path::Path;

use crate::bundle::read_bundle;
use crate::db::DirtDb;
use crate::format::{hex_encode, yaml_kv};
use crate::parser::parse_decl;
use crate::validate::DirtError;

/// Stage 4.2: Content-addressed, capability-audited package registry.
/// Packages are addressed strictly by their BLAKE3 bundle digest (zero name squatting)
/// and audited against caller-approved `needs` capabilities before install.
pub fn pkg_publish(db: &DirtDb, branch: &str, registry_dir: &Path) -> Result<String, DirtError> {
    fs::create_dir_all(registry_dir).map_err(|e| DirtError::new("IoFailed", e.to_string(), None))?;
    let tmp_bundle = registry_dir.join(format!(".tmp_{}.dirt.bundle", branch.replace('/', "_")));
    let _ = db.bundle_branch(branch, &tmp_bundle)?;

    let bytes = fs::read(&tmp_bundle).map_err(|e| DirtError::new("IoFailed", e.to_string(), None))?;
    let pkg_hash = hex_encode(blake3::hash(&bytes).as_bytes());
    let final_bundle = registry_dir.join(format!("{}.dirt.bundle", pkg_hash));
    fs::rename(&tmp_bundle, &final_bundle).map_err(|e| DirtError::new("IoFailed", e.to_string(), None))?;

    // Compute exact capability manifest from the bundle's declarations (effects + extern layers!)
    let bundle = read_bundle(&final_bundle)?;
    let mut needs: BTreeSet<String> = BTreeSet::new();
    for d in &bundle.defs {
        if let Ok(decl) = parse_decl(&d.source) {
            for eff in decl.effects() {
                needs.insert(eff);
            }
            if let crate::ast::Decl::Layer { name, is_extern: true, .. } = decl {
                needs.insert(format!("extern:{}", name));
            }
        }
    }
    let needs_csv: String = needs.into_iter().collect::<Vec<_>>().join(",");
    let manifest_path = registry_dir.join(format!("{}.manifest", pkg_hash));
    let manifest = yaml_kv(&[
        ("pkg_hash", pkg_hash.clone()),
        ("branch", branch.to_string()),
        ("defs", bundle.defs.len().to_string()),
        ("needs", needs_csv.clone()),
    ]);
    fs::write(&manifest_path, manifest).map_err(|e| DirtError::new("IoFailed", e.to_string(), None))?;

    Ok(yaml_kv(&[
        ("published", pkg_hash),
        ("needs", needs_csv),
        ("defs", bundle.defs.len().to_string()),
    ]))
}

pub fn pkg_install(
    db: &DirtDb,
    pkg_hash: &str,
    registry_dir: &Path,
    allow_needs_csv: &str,
    target_branch: Option<&str>,
    author: &str,
) -> Result<String, DirtError> {
    let bundle_path = registry_dir.join(format!("{}.dirt.bundle", pkg_hash));
    if !bundle_path.exists() {
        return Err(DirtError::new(
            "NotFound",
            format!("package '{}' not found in registry '{}'", pkg_hash, registry_dir.display()),
            None,
        ));
    }
    let bytes = fs::read(&bundle_path).map_err(|e| DirtError::new("IoFailed", e.to_string(), None))?;
    let actual_hash = hex_encode(blake3::hash(&bytes).as_bytes());
    if actual_hash != pkg_hash {
        return Err(DirtError::new(
            "CorruptedBundle",
            format!("package hash mismatch: expected {}, got {}", pkg_hash, actual_hash),
            None,
        ));
    }

    // Recompute capabilities directly from the verified bundle's AST (never trust manifest alone!)
    let bundle = read_bundle(&bundle_path)?;
    let allowed: BTreeSet<String> = allow_needs_csv
        .split(',')
        .map(|s| s.trim().to_string())
        .filter(|s| !s.is_empty())
        .collect();
    let mut denied: Vec<String> = Vec::new();
    for d in &bundle.defs {
        let decl = parse_decl(&d.source)?;
        for eff in decl.effects() {
            if !allowed.contains(&eff) && !denied.contains(&eff) {
                denied.push(eff);
            }
        }
        if let crate::ast::Decl::Layer { name, is_extern: true, .. } = decl {
            let cap = format!("extern:{}", name);
            if !allowed.contains(&cap) && !denied.contains(&cap) {
                denied.push(cap);
            }
        }
    }
    if !denied.is_empty() {
        return Err(DirtError::new(
            "CapabilityAuditFailed",
            format!(
                "package '{}' requires unapproved capabilities: {}",
                &pkg_hash[..12.min(pkg_hash.len())],
                denied.join(", ")
            ),
            Some(&format!("re-run with `--allow-needs {}` if you trust these effects", denied.join(","))),
        ));
    }

    let branch = target_branch
        .map(|s| s.to_string())
        .unwrap_or_else(|| format!("pkg/{}", &pkg_hash[..12.min(pkg_hash.len())]));
    db.pull_bundle(&bundle_path, Some(&branch), author)
}
