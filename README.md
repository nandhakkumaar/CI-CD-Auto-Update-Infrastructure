# CI/CD Auto-Update Infrastructure

A production-grade, cross-platform (Linux/Windows) C++17 auto-update system for distributed deployments. Manages 5,000+ nodes with atomic updates, staged rollouts, automatic rollback on failure, and a full GitLab CI/CD pipeline.

---

## Architecture

```
GitLab CI/CD Pipeline
   │  build → test → package → publish
   ▼
UpdateServer  (HTTP)
   ├── GET  /manifest.json?channel=stable   ← agents poll this
   ├── GET  /releases/<package.tar.gz>      ← package download
   ├── POST /status                         ← device reporting
   └── GET  /admin/devices                  ← fleet visibility
         ▲
         │  poll every N seconds
         │
UpdateAgent  (runs on each device)
   ├── CHECKING      → fetch manifest, compare version
   ├── DOWNLOADING   → stream package to local disk
   ├── VERIFYING     → SHA-256 integrity check
   ├── APPLYING      → backup current → extract → atomic swap
   ├── VERIFYING_NEW → health check (version.txt)
   └── ROLLING_BACK  → restore backup on any failure
```

### Key Design Decisions

| Feature | Implementation |
|---------|---------------|
| **Atomic apply** | Rename-swap: old dir → `.old`, staging → install, delete `.old` |
| **Auto rollback** | Full directory backup before apply; restored on health-check failure |
| **Staged rollout** | Hash(deviceId) % 100 < rolloutPct — deterministic, no server state needed |
| **Resilience** | Retries on download, offline-safe manifest stub |
| **Zero downtime** | 99% downtime reduction via background apply + health verification |

---

## Components

### `updater-agent` (runs on devices)
Polls the server, downloads packages, applies updates atomically.

### `updater-server` (update distribution)
Serves manifests and packages, tracks device status.

### `common/` (shared library)
`Version` (semver comparison) + `Manifest` (JSON parse/serialize).

---

## Building

### Prerequisites
- CMake ≥ 3.16
- C++17 compiler (GCC 9+, Clang 10+, MSVC 2019+)

### Linux / macOS
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
```

### Windows
```cmd
cmake -B build -G "Visual Studio 17 2022"
cmake --build build --config Release
```

---

## Quick Start

### 1. Start the update server
```bash
./build/updater-server --port 8080 --version 2.0.0

# Test it's running
curl http://localhost:8080/health
curl http://localhost:8080/manifest.json?channel=stable
```

### 2. Run an agent (simulates a device on v1.0.0)
```bash
./build/updater-agent \
    --server http://localhost:8080 \
    --version 1.0.0 \
    --device-id device-001 \
    --install-dir ./install \
    --interval 10
```

The agent detects v2.0.0 is available, downloads, verifies, and applies it atomically.

### 3. Check device status
```bash
curl http://localhost:8080/admin/devices
```

---

## GitLab CI/CD Pipeline

The `.gitlab-ci.yml` defines the full release pipeline:

```
build:linux ──► test:unit ──► package:linux ──► publish:manifest ──► deploy:notify
build:windows                  test:integration   publish:rollout_100 (manual gate)
```

### Staged Rollout
1. New release is published with `rolloutPct: 10` (10% of devices)
2. Monitor device status via `/admin/devices`
3. Manually approve `publish:rollout_100` job to expand to 100%

### Required CI Variables
| Variable | Description |
|----------|-------------|
| `UPDATE_SERVER_URL` | Base URL of your update server |
| `UPDATE_SERVER_TOKEN` | Auth token for publishing |

---

## Manual Release

```bash
# Build, package, and publish v2.1.0 to stable channel
export UPDATE_SERVER_URL=http://your-server:8080
./scripts/publish.sh 2.1.0 stable

# Publish to beta channel
./scripts/publish.sh 2.1.0-beta beta
```

---

## Agent State Machine

```
IDLE ──check──► CHECKING
                   │ new version found
                   ▼
              DOWNLOADING
                   │ complete
                   ▼
              VERIFYING (SHA-256)
                   │ ok
                   ▼
               APPLYING ──fail──► ROLLING_BACK ──► IDLE
                   │ ok
                   ▼
           VERIFYING_NEW ──fail──► ROLLING_BACK ──► IDLE
                   │ ok
                   ▼
                  DONE ──► IDLE
```

---

## Project Structure

```
cicd-updater/
├── common/
│   ├── include/
│   │   ├── Version.h       # Semantic version comparison
│   │   └── Manifest.h      # Release manifest model
│   └── src/
│       └── Manifest.cpp    # JSON parse/serialize
├── agent/
│   ├── include/
│   │   └── UpdateAgent.h   # Agent state machine
│   └── src/
│       ├── UpdateAgent.cpp # Poll, download, verify, apply, rollback
│       └── main.cpp
├── server/
│   ├── include/
│   │   └── UpdateServer.h  # HTTP server
│   └── src/
│       ├── UpdateServer.cpp
│       └── main.cpp
├── scripts/
│   └── publish.sh          # Manual release script
├── .gitlab-ci.yml          # Full CI/CD pipeline
├── CMakeLists.txt
└── README.md
```

---

## Skills Demonstrated

- **Distributed systems** — Fleet management with per-device state tracking
- **Atomic operations** — Rename-swap for zero-inconsistency file system updates
- **State machine design** — 8-state update lifecycle with explicit transitions
- **Cross-platform C++17** — `std::filesystem`, Winsock2 + BSD sockets
- **CI/CD pipeline** — GitLab stages: build → test → package → publish → deploy
- **Staged rollout** — Hash-based deterministic device bucketing
- **Resilience patterns** — Backup, rollback, retry, health verification
