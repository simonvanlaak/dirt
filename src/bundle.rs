use std::fs;
use std::path::Path;

use crate::validate::DirtError;

const MAGIC: &[u8; 5] = b"BLND\x01";

#[derive(Debug, Clone)]
pub struct BundleDef {
    pub hash: Vec<u8>,
    pub kind: String,
    pub ast: Vec<u8>,
    pub source: String,
    pub type_sig: String,
    pub effects: String,
    pub errors: String,
}

#[derive(Debug, Clone)]
pub struct BundleBinding {
    pub name: String,
    pub kind: String,
    pub version: i64,
    pub def_hash: Vec<u8>,
}

#[derive(Debug, Clone)]
pub struct Bundle {
    pub branch: String,
    pub defs: Vec<BundleDef>,
    pub deps: Vec<(Vec<u8>, Vec<u8>)>,
    pub bindings: Vec<BundleBinding>,
}

fn put_u32(buf: &mut Vec<u8>, n: u32) {
    buf.extend_from_slice(&n.to_le_bytes());
}

fn put_i64(buf: &mut Vec<u8>, n: i64) {
    buf.extend_from_slice(&n.to_le_bytes());
}

fn put_bytes(buf: &mut Vec<u8>, b: &[u8]) {
    put_u32(buf, b.len() as u32);
    buf.extend_from_slice(b);
}

fn put_str(buf: &mut Vec<u8>, s: &str) {
    put_bytes(buf, s.as_bytes());
}

struct Cursor<'a> {
    data: &'a [u8],
    pos: usize,
}

impl<'a> Cursor<'a> {
    fn take(&mut self, n: usize) -> Result<&'a [u8], DirtError> {
        if self.pos + n > self.data.len() {
            return Err(DirtError::new("Corrupted", "unexpected EOF in .dirt.bundle", None));
        }
        let s = &self.data[self.pos..self.pos + n];
        self.pos += n;
        Ok(s)
    }

    fn u32(&mut self) -> Result<u32, DirtError> {
        let b: [u8; 4] = self.take(4)?.try_into().unwrap();
        Ok(u32::from_le_bytes(b))
    }

    fn i64(&mut self) -> Result<i64, DirtError> {
        let b: [u8; 8] = self.take(8)?.try_into().unwrap();
        Ok(i64::from_le_bytes(b))
    }

    fn bytes(&mut self) -> Result<Vec<u8>, DirtError> {
        let len = self.u32()? as usize;
        Ok(self.take(len)?.to_vec())
    }

    fn string(&mut self) -> Result<String, DirtError> {
        let b = self.bytes()?;
        String::from_utf8(b).map_err(|_| DirtError::new("Corrupted", "invalid UTF-8 in bundle", None))
    }
}

pub fn write_bundle(path: &Path, bundle: &Bundle) -> Result<usize, DirtError> {
    let mut buf = Vec::new();
    buf.extend_from_slice(MAGIC);
    put_str(&mut buf, &bundle.branch);

    put_u32(&mut buf, bundle.defs.len() as u32);
    for d in &bundle.defs {
        put_bytes(&mut buf, &d.hash);
        put_str(&mut buf, &d.kind);
        put_bytes(&mut buf, &d.ast);
        put_str(&mut buf, &d.source);
        put_str(&mut buf, &d.type_sig);
        put_str(&mut buf, &d.effects);
        put_str(&mut buf, &d.errors);
    }

    put_u32(&mut buf, bundle.deps.len() as u32);
    for (a, b) in &bundle.deps {
        put_bytes(&mut buf, a);
        put_bytes(&mut buf, b);
    }

    put_u32(&mut buf, bundle.bindings.len() as u32);
    for b in &bundle.bindings {
        put_str(&mut buf, &b.name);
        put_str(&mut buf, &b.kind);
        put_i64(&mut buf, b.version);
        put_bytes(&mut buf, &b.def_hash);
    }

    fs::write(path, &buf).map_err(|e| DirtError::new("IoFailed", e.to_string(), None))?;
    Ok(buf.len())
}

pub fn read_bundle(path: &Path) -> Result<Bundle, DirtError> {
    let data = fs::read(path).map_err(|e| DirtError::new("IoFailed", e.to_string(), None))?;
    let mut cur = Cursor { data: &data, pos: 0 };
    if cur.take(5)? != MAGIC {
        return Err(DirtError::new("Corrupted", "invalid .dirt.bundle header", None));
    }
    let branch = cur.string()?;

    let ndefs = cur.u32()? as usize;
    let mut defs = Vec::with_capacity(ndefs);
    for _ in 0..ndefs {
        let hash = cur.bytes()?;
        let kind = cur.string()?;
        let ast = cur.bytes()?;
        let source = cur.string()?;
        let type_sig = cur.string()?;
        let effects = cur.string()?;
        let errors = cur.string()?;
        // Verify content hash integrity on import!
        let recomputed = blake3::hash(&ast).as_bytes().to_vec();
        if hash != recomputed {
            return Err(DirtError::new(
                "Corrupted",
                format!("bundle def hash mismatch for kind '{}'", kind),
                None,
            ));
        }
        defs.push(BundleDef {
            hash,
            kind,
            ast,
            source,
            type_sig,
            effects,
            errors,
        });
    }

    let ndeps = cur.u32()? as usize;
    let mut deps = Vec::with_capacity(ndeps);
    for _ in 0..ndeps {
        deps.push((cur.bytes()?, cur.bytes()?));
    }

    let nbinds = cur.u32()? as usize;
    let mut bindings = Vec::with_capacity(nbinds);
    for _ in 0..nbinds {
        bindings.push(BundleBinding {
            name: cur.string()?,
            kind: cur.string()?,
            version: cur.i64()?,
            def_hash: cur.bytes()?,
        });
    }

    Ok(Bundle {
        branch,
        defs,
        deps,
        bindings,
    })
}
