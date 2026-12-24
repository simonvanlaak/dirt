#!/bin/sh
set -eu

REPO="simonvanlaak/dirt"
INSTALL_DIR="${DIRT_INSTALL_DIR:-$HOME/.local/bin}"

OS="$(uname -s)"
ARCH="$(uname -m)"

case "$OS" in
  Linux) OS_TAG="linux" ;;
  *)
    echo "error: unsupported OS '$OS' (prebuilt binaries ship for Linux x86_64; other platforms can compile dirt-bootstrap.c from GitHub Releases)" >&2
    exit 1
    ;;
esac

case "$ARCH" in
  x86_64|amd64) ARCH_TAG="x86_64" ;;
  *)
    echo "error: unsupported arch '$ARCH' (prebuilt binaries ship for Linux x86_64; other platforms can compile dirt-bootstrap.c from GitHub Releases)" >&2
    exit 1
    ;;
esac

ASSET="dirt-${OS_TAG}-${ARCH_TAG}"
BASE_URL="${DIRT_RELEASE_BASE_URL:-https://github.com/${REPO}/releases/latest/download}"

TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

echo "Downloading ${ASSET} from ${BASE_URL}..."
curl -fsSL "${BASE_URL}/${ASSET}" -o "${TMP_DIR}/${ASSET}"
curl -fsSL "${BASE_URL}/SHA256SUMS" -o "${TMP_DIR}/SHA256SUMS"

EXPECTED="$(grep " ${ASSET}\$" "${TMP_DIR}/SHA256SUMS" | awk '{print $1}')"
if [ -z "$EXPECTED" ]; then
  echo "error: ${ASSET} not found in SHA256SUMS" >&2
  exit 1
fi

if command -v sha256sum >/dev/null 2>&1; then
  ACTUAL="$(sha256sum "${TMP_DIR}/${ASSET}" | awk '{print $1}')"
elif command -v shasum >/dev/null 2>&1; then
  ACTUAL="$(shasum -a 256 "${TMP_DIR}/${ASSET}" | awk '{print $1}')"
else
  echo "error: neither sha256sum nor shasum found; cannot verify download integrity" >&2
  exit 1
fi

if [ "$EXPECTED" != "$ACTUAL" ]; then
  echo "error: SHA-256 mismatch for ${ASSET} (expected ${EXPECTED}, got ${ACTUAL})" >&2
  exit 1
fi

mkdir -p "$INSTALL_DIR"
chmod +x "${TMP_DIR}/${ASSET}"
mv -f "${TMP_DIR}/${ASSET}" "${INSTALL_DIR}/dirt"

echo "Installed dirt to ${INSTALL_DIR}/dirt (SHA-256 verified)."
"${INSTALL_DIR}/dirt" --version || true
"${INSTALL_DIR}/dirt" skill --install || true

case ":${PATH}:" in
  *":${INSTALL_DIR}:"*) ;;
  *)
    echo "note: add ${INSTALL_DIR} to your PATH:"
    echo "  export PATH=\"${INSTALL_DIR}:\$PATH\""
    ;;
esac
