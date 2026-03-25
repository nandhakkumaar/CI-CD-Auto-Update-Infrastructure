#!/usr/bin/env bash
# =============================================================================
# publish.sh — Build, package, and publish a new release manually
#
# Usage:
#   ./scripts/publish.sh <version> [channel]
#
# Examples:
#   ./scripts/publish.sh 2.1.0
#   ./scripts/publish.sh 2.1.0-beta beta
#
# Requires: cmake, sha256sum (or shasum on macOS), curl
# =============================================================================
set -euo pipefail

VERSION="${1:?Usage: $0 <version> [channel]}"
CHANNEL="${2:-stable}"
RELEASES_DIR="releases"
APP_NAME="myapp"
BUILD_DIR="build"

echo "========================================"
echo " Publishing ${APP_NAME} v${VERSION}"
echo " Channel: ${CHANNEL}"
echo "========================================"

# ── 1. Build ──────────────────────────────────────────────────────────────────
echo ""
echo "[1/5] Building..."
cmake -B "${BUILD_DIR}" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTS=OFF
cmake --build "${BUILD_DIR}" --parallel "$(nproc 2>/dev/null || sysctl -n hw.ncpu)"

# ── 2. Create package ─────────────────────────────────────────────────────────
echo ""
echo "[2/5] Packaging..."
mkdir -p "${RELEASES_DIR}"

PKG_DIR="${APP_NAME}-${VERSION}"
rm -rf "${PKG_DIR}"
mkdir -p "${PKG_DIR}/bin"

cp "${BUILD_DIR}/updater-agent"  "${PKG_DIR}/bin/" 2>/dev/null || \
cp "${BUILD_DIR}/Release/updater-agent.exe" "${PKG_DIR}/bin/" 2>/dev/null || true

cp "${BUILD_DIR}/updater-server" "${PKG_DIR}/bin/" 2>/dev/null || \
cp "${BUILD_DIR}/Release/updater-server.exe" "${PKG_DIR}/bin/" 2>/dev/null || true

cp README.md "${PKG_DIR}/" 2>/dev/null || true
echo "${VERSION}" > "${PKG_DIR}/version.txt"

PKG_FILE="${RELEASES_DIR}/${APP_NAME}-${VERSION}.tar.gz"
tar -czf "${PKG_FILE}" "${PKG_DIR}"
rm -rf "${PKG_DIR}"
echo "  Created: ${PKG_FILE}"

# ── 3. Compute SHA-256 ────────────────────────────────────────────────────────
echo ""
echo "[3/5] Computing SHA-256..."
if command -v sha256sum &>/dev/null; then
    SHA256=$(sha256sum "${PKG_FILE}" | awk '{print $1}')
elif command -v shasum &>/dev/null; then
    SHA256=$(shasum -a 256 "${PKG_FILE}" | awk '{print $1}')
else
    echo "ERROR: No sha256 tool found"
    exit 1
fi
PKG_SIZE=$(wc -c < "${PKG_FILE}" | tr -d ' ')
echo "  SHA256: ${SHA256}"
echo "  Size:   ${PKG_SIZE} bytes"

# ── 4. Write manifest ─────────────────────────────────────────────────────────
echo ""
echo "[4/5] Writing manifest..."
PKG_FILENAME="$(basename "${PKG_FILE}")"
SERVER_URL="${UPDATE_SERVER_URL:-http://localhost:8080}"

cat > manifest.json << EOF
{
  "version":     "${VERSION}",
  "channel":     "${CHANNEL}",
  "packageUrl":  "${SERVER_URL}/releases/${PKG_FILENAME}",
  "sha256":      "${SHA256}",
  "size":        ${PKG_SIZE},
  "releaseNotes":"Manual release ${VERSION}",
  "mandatory":   false,
  "rolloutPct":  100
}
EOF
echo "  Written: manifest.json"
cat manifest.json

# ── 5. Publish (optional) ─────────────────────────────────────────────────────
echo ""
echo "[5/5] Publishing..."
if [ -z "${UPDATE_SERVER_URL:-}" ]; then
    echo "  UPDATE_SERVER_URL not set — skipping publish"
    echo "  To publish manually:"
    echo "    export UPDATE_SERVER_URL=http://your-server:8080"
    echo "    $0 ${VERSION} ${CHANNEL}"
else
    curl -sf -X POST \
        -H "Content-Type: application/json" \
        -d @manifest.json \
        "${UPDATE_SERVER_URL}/publish"
    echo "  Published to ${UPDATE_SERVER_URL}"
fi

echo ""
echo "========================================"
echo " Done! v${VERSION} is ready."
echo "========================================"
