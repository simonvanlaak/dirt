pub const SCHEMA_SQL: &str = r#"
PRAGMA foreign_keys = ON;
PRAGMA journal_mode = WAL;

CREATE TABLE IF NOT EXISTS meta (
    key   TEXT PRIMARY KEY,
    value TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS defs (
    seq_id      INTEGER PRIMARY KEY AUTOINCREMENT,
    hash        BLOB NOT NULL UNIQUE,
    kind        TEXT NOT NULL CHECK (kind IN (
                    'fn', 'struct', 'enum', 'error', 'effect',
                    'layer', 'law', 'proof', 'host_test'
                )),
    ast         BLOB NOT NULL,
    source      TEXT NOT NULL DEFAULT '',
    type_sig    TEXT NOT NULL,
    effects     TEXT NOT NULL DEFAULT '',
    errors      TEXT NOT NULL DEFAULT '',
    created_at  INTEGER NOT NULL
);

CREATE INDEX IF NOT EXISTS idx_defs_kind    ON defs(kind);
CREATE INDEX IF NOT EXISTS idx_defs_effects ON defs(effects);

CREATE TABLE IF NOT EXISTS def_deps (
    def_hash    BLOB NOT NULL REFERENCES defs(hash),
    dep_hash    BLOB NOT NULL REFERENCES defs(hash),
    PRIMARY KEY (def_hash, dep_hash)
);

CREATE INDEX IF NOT EXISTS idx_def_deps_reverse ON def_deps(dep_hash);

CREATE TABLE IF NOT EXISTS snapshots (
    seq_id      INTEGER PRIMARY KEY AUTOINCREMENT,
    hash        BLOB NOT NULL UNIQUE,
    parent_a    BLOB REFERENCES snapshots(hash),
    parent_b    BLOB REFERENCES snapshots(hash),
    author      TEXT NOT NULL,
    message     TEXT NOT NULL DEFAULT '',
    created_at  INTEGER NOT NULL
);

CREATE TABLE IF NOT EXISTS snapshot_bindings (
    snapshot_hash BLOB NOT NULL REFERENCES snapshots(hash),
    name          TEXT NOT NULL,
    kind          TEXT NOT NULL,
    version       INTEGER NOT NULL,
    def_hash      BLOB NOT NULL REFERENCES defs(hash),
    source        TEXT NOT NULL DEFAULT '',
    PRIMARY KEY (snapshot_hash, name, kind)
);

CREATE INDEX IF NOT EXISTS idx_bindings_def ON snapshot_bindings(def_hash);

CREATE TABLE IF NOT EXISTS branches (
    name          TEXT PRIMARY KEY,
    snapshot_hash BLOB NOT NULL REFERENCES snapshots(hash)
);

CREATE TABLE IF NOT EXISTS verdicts (
    law_hash        BLOB NOT NULL REFERENCES defs(hash),
    proof_hash      BLOB NOT NULL,
    checker_version TEXT NOT NULL,
    kind            TEXT NOT NULL CHECK (kind IN ('type', 'proof', 'mutation', 'host_test')),
    prover          TEXT NOT NULL DEFAULT '',
    status          TEXT NOT NULL CHECK (status IN ('pass', 'fail', 'timeout')),
    detail          TEXT NOT NULL DEFAULT '',
    checked_at      INTEGER NOT NULL,
    PRIMARY KEY (law_hash, proof_hash, checker_version, kind)
);

CREATE TABLE IF NOT EXISTS proposals (
    id            INTEGER PRIMARY KEY AUTOINCREMENT,
    target_branch TEXT NOT NULL REFERENCES branches(name),
    base_snapshot BLOB NOT NULL REFERENCES snapshots(hash),
    head_snapshot BLOB NOT NULL REFERENCES snapshots(hash),
    status        TEXT NOT NULL CHECK (status IN ('open', 'checking', 'merged', 'rejected')),
    created_at    INTEGER NOT NULL
);
"#;

pub const CANONICAL_ROOT_ERRORS: &[&str] = &[
    "NotFound",
    "AlreadyExists",
    "InvalidInput",
    "PermissionDenied",
    "Unauthenticated",
    "Conflict",
    "Exhausted",
    "Timeout",
    "Unavailable",
    "IoFailed",
    "Corrupted",
];

pub const DEF_KINDS: &[&str] = &[
    "fn",
    "struct",
    "enum",
    "error",
    "effect",
    "layer",
    "law",
    "proof",
    "host_test",
];
