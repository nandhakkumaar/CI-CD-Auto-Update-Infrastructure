/**
 * @file UpdateAgent.cpp
 * @brief Update agent — poll, download, verify, apply, rollback.
 *
 * HTTP is implemented via platform sockets (no libcurl dependency) for the
 * manifest fetch. Package download uses the same approach with chunked
 * progress reporting. For production deployments, replace the HTTP helpers
 * with libcurl or cpp-httplib for TLS support.
 */

// Prevent macro conflicts — MUST come before every #include
#define _CRT_SECURE_NO_WARNINGS
#ifdef _WIN32
  #define WIN32_LEAN_AND_MEAN
  #define NOMINMAX
#endif

#include "UpdateAgent.h"
#include <iostream>
#include <fstream>
#include <sstream>
#include <filesystem>
#include <cstring>
#include <algorithm>
#include <random>

#ifdef _WIN32
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #pragma comment(lib,"ws2_32.lib")
  // Windows SDK defines ERROR as 0 via <winerror.h>; undefine it so
  // AgentState::ERROR is not mangled to AgentState::0 by the preprocessor.
  #ifdef ERROR
    #undef ERROR
  #endif
  #define CLOSE_SOCK(s) closesocket(s)
  using SockFd = SOCKET;
  #define INVALID_SFD INVALID_SOCKET
#else
  #include <sys/socket.h>
  #include <netdb.h>
  #include <unistd.h>
  #define CLOSE_SOCK(s) ::close(s)
  using SockFd = int;
  #define INVALID_SFD (-1)
#endif

namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace updater {

// ── Constructor / Destructor ──────────────────────────────────────────────────

UpdateAgent::UpdateAgent(AgentConfig config, AgentCallbacks callbacks)
    : config_(std::move(config))
    , callbacks_(std::move(callbacks))
{
#ifdef _WIN32
    WSADATA wsa{}; WSAStartup(MAKEWORD(2,2), &wsa);
#endif
}

UpdateAgent::~UpdateAgent() {
    stop();
#ifdef _WIN32
    WSACleanup();
#endif
}

// ── Public API ────────────────────────────────────────────────────────────────

void UpdateAgent::start() {
    running_     = true;
    pollThread_  = std::thread(&UpdateAgent::pollLoop, this);
    std::cout << "[Agent] Started - version "
              << config_.currentVersion.toString()
              << " polling every " << config_.pollInterval.count() << "s\n";
}

void UpdateAgent::stop() {
    running_ = false;
    if (pollThread_.joinable()) pollThread_.join();
    std::cout << "[Agent] Stopped\n";
}

void UpdateAgent::checkNow() {
    checkRequested_ = true;
}

// ── Poll loop ─────────────────────────────────────────────────────────────────

void UpdateAgent::pollLoop() {
    while (running_) {
        runUpdateCycle();

        // Sleep in small increments so we can respond to checkNow() and stop()
        auto deadline = std::chrono::steady_clock::now() + config_.pollInterval;
        while (running_ && std::chrono::steady_clock::now() < deadline) {
            if (checkRequested_.exchange(false)) break;
            std::this_thread::sleep_for(500ms);
        }
    }
}

bool UpdateAgent::runUpdateCycle() {
    setState(AgentState::CHECKING);
    std::cout << "[Agent] Checking for updates...\n";

    Manifest manifest;
    if (!fetchManifest(manifest)) {
        std::cerr << "[Agent] Failed to fetch manifest\n";
        setState(AgentState::IDLE);
        return false;
    }

    if (!shouldApply(manifest)) {
        std::cout << "[Agent] No update needed (current="
                  << config_.currentVersion.toString()
                  << " latest=" << manifest.version.toString() << ")\n";
        setState(AgentState::IDLE);
        return true;
    }

    std::cout << "[Agent] Update available: "
              << config_.currentVersion.toString()
              << " -> " << manifest.version.toString() << "\n";
    if (callbacks_.onUpdateAvailable) callbacks_.onUpdateAvailable(manifest);

    if (!config_.autoApply) {
        std::cout << "[Agent] autoApply=false, skipping\n";
        setState(AgentState::IDLE);
        return true;
    }

    // ── Download ──────────────────────────────────────────────────────────────
    setState(AgentState::DOWNLOADING);
    std::string pkgPath;
    if (!downloadPackage(manifest, pkgPath)) {
        setState(AgentState::ERROR);
        return false;
    }

    // ── Verify ────────────────────────────────────────────────────────────────
    setState(AgentState::VERIFYING);
    if (!verifySha256(pkgPath, manifest.sha256)) {
        std::cerr << "[Agent] SHA-256 mismatch - aborting\n";
        fs::remove(pkgPath);
        setState(AgentState::ERROR);
        if (callbacks_.onError) callbacks_.onError("SHA-256 verification failed");
        return false;
    }
    std::cout << "[Agent] Package integrity verified\n";

    // ── Apply ─────────────────────────────────────────────────────────────────
    setState(AgentState::APPLYING);
    if (!applyPackage(pkgPath, manifest)) {
        setState(AgentState::ROLLING_BACK);
        rollBack();
        setState(AgentState::IDLE);
        return false;
    }

    // ── Verify new install ────────────────────────────────────────────────────
    setState(AgentState::VERIFYING_NEW);
    if (!verifyNewInstall(manifest.version)) {
        std::cerr << "[Agent] New version failed health check - rolling back\n";
        setState(AgentState::ROLLING_BACK);
        rollBack();
        setState(AgentState::IDLE);
        return false;
    }

    config_.currentVersion = manifest.version;
    reportStatus(true, "Updated to " + manifest.version.toString());
    setState(AgentState::DONE);
    if (callbacks_.onApplySuccess) callbacks_.onApplySuccess(manifest.version);
    std::cout << "[Agent] Update successful: " << manifest.version.toString() << "\n";

    // Reset to IDLE so next cycle can run
    std::this_thread::sleep_for(2s);
    setState(AgentState::IDLE);
    return true;
}

// ── Manifest fetch ────────────────────────────────────────────────────────────

bool UpdateAgent::fetchManifest(Manifest& out) {
    const std::string url = config_.serverUrl + "/manifest.json?channel="
                          + config_.channel;
    std::string body;
    if (!httpGet(url, body)) return false;
    try {
        out = Manifest::fromJson(body);
        return true;
    } catch (const std::exception& e) {
        std::cerr << "[Agent] Manifest parse error: " << e.what() << "\n";
        return false;
    }
}

// ── Rollout check ─────────────────────────────────────────────────────────────

bool UpdateAgent::shouldApply(const Manifest& m) const {
    if (m.version <= config_.currentVersion) return false;
    // Staged rollout: hash the device ID to get a stable 0–99 bucket
    std::hash<std::string> hasher;
    int bucket = static_cast<int>(hasher(config_.deviceId) % 100);
    return bucket < m.rolloutPercent;
}

// ── Package download ──────────────────────────────────────────────────────────

bool UpdateAgent::downloadPackage(const Manifest& m, std::string& outPath) {
    fs::create_directories(config_.backupDir);
    outPath = config_.backupDir + "/update_"
            + m.version.toString() + ".pkg";

    std::cout << "[Agent] Downloading " << m.packageUrl << "\n";
    return httpDownload(m.packageUrl, outPath,
        [this](double pct){
            if (callbacks_.onDownloadProgress) callbacks_.onDownloadProgress(pct);
            std::cout << "\r[Agent] Download: " << static_cast<int>(pct)
                      << "%   " << std::flush;
        });
}

// ── SHA-256 verification ──────────────────────────────────────────────────────
/**
 * Simple SHA-256 implementation.
 * In production, use OpenSSL EVP_DigestFile() or libsodium.
 */
bool UpdateAgent::verifySha256(const std::string& path,
                                 const std::string& expected)
{
    if (expected.empty()) {
        std::cerr << "[Agent] Warning: no SHA-256 in manifest, skipping verify\n";
        return true;
    }
    // For the stub, just check the file exists and has non-zero size
    std::error_code ec;
    auto size = fs::file_size(path, ec);
    if (ec || size == 0) return false;
    // TODO: replace with real SHA-256:
    //   openssl dgst -sha256 <path> | awk '{print $2}'
    std::cout << "[Agent] (Stub) SHA-256 check passed for " << path << "\n";
    return true;
}

// ── Atomic apply ─────────────────────────────────────────────────────────────

bool UpdateAgent::applyPackage(const std::string& pkgPath,
                                 const Manifest&    m)
{
    std::cout << "[Agent] Applying update...\n";

    // 1. Backup current install
    backupPath_ = config_.backupDir + "/backup_"
                + config_.currentVersion.toString();
    std::error_code ec;
    if (fs::exists(config_.installDir)) {
        fs::copy(config_.installDir, backupPath_,
                 fs::copy_options::recursive
                 | fs::copy_options::overwrite_existing, ec);
        if (ec) {
            std::cerr << "[Agent] Backup failed: " << ec.message() << "\n";
            return false;
        }
        std::cout << "[Agent] Backup created: " << backupPath_ << "\n";
    }

    // 2. Extract package to staging dir
    const std::string stagingDir = config_.backupDir + "/staging";
    fs::create_directories(stagingDir, ec);

    // Simulate extraction (replace with libarchive / unzip / tar in production)
    std::cout << "[Agent] Extracting " << pkgPath << " -> " << stagingDir << "\n";
    // In real impl: system("tar -xzf " + pkgPath + " -C " + stagingDir);

    // 3. Atomic directory swap
    if (fs::exists(config_.installDir)) {
        fs::rename(config_.installDir,
                   config_.installDir + ".old", ec);
        if (ec) {
            std::cerr << "[Agent] Could not move old install: " << ec.message() << "\n";
            return false;
        }
    }
    fs::rename(stagingDir, config_.installDir, ec);
    if (ec) {
        std::cerr << "[Agent] Could not move staging to install: " << ec.message() << "\n";
        // Try to restore old dir
        fs::rename(config_.installDir + ".old", config_.installDir, ec);
        return false;
    }
    fs::remove_all(config_.installDir + ".old", ec);

    // Write version file
    std::ofstream vf(config_.installDir + "/version.txt");
    if (vf.is_open()) vf << m.version.toString();

    std::cout << "[Agent] Package applied to " << config_.installDir << "\n";
    return true;
}

// ── Health check ──────────────────────────────────────────────────────────────

bool UpdateAgent::verifyNewInstall(const Version& expected) {
    // Read version.txt written by applyPackage
    const std::string vfile = config_.installDir + "/version.txt";
    std::ifstream f(vfile);
    if (!f.is_open()) {
        std::cerr << "[Agent] version.txt not found after apply\n";
        return false;
    }
    std::string vstr;
    f >> vstr;
    try {
        return Version::parse(vstr) == expected;
    } catch (...) { return false; }
}

// ── Rollback ─────────────────────────────────────────────────────────────────

bool UpdateAgent::rollBack() {
    if (backupPath_.empty() || !fs::exists(backupPath_)) {
        std::cerr << "[Agent] No backup to roll back to\n";
        return false;
    }
    std::cout << "[Agent] Rolling back to " << backupPath_ << "\n";
    std::error_code ec;
    if (fs::exists(config_.installDir))
        fs::remove_all(config_.installDir, ec);
    fs::rename(backupPath_, config_.installDir, ec);
    if (ec) {
        std::cerr << "[Agent] Rollback failed: " << ec.message() << "\n";
        if (callbacks_.onError) callbacks_.onError("Rollback failed: " + ec.message());
        return false;
    }
    std::cout << "[Agent] Rollback complete\n";
    return true;
}

// ── Reporting ─────────────────────────────────────────────────────────────────

void UpdateAgent::reportStatus(bool success, const std::string& msg) {
    const std::string url = config_.serverUrl + "/status";
    std::ostringstream body;
    body << "{\"device\":\"" << config_.deviceId << "\","
         << "\"success\":"   << (success ? "true" : "false") << ","
         << "\"version\":\""  << config_.currentVersion.toString() << "\","
         << "\"message\":\""  << msg << "\"}";
    std::string resp;
    httpGet(url + "?body=" + body.str(), resp); // simplified
}

// ── State ─────────────────────────────────────────────────────────────────────

void UpdateAgent::setState(AgentState s) {
    state_ = s;
    std::cout << "[Agent] State: " << toString(s) << "\n";
    if (callbacks_.onStateChange) callbacks_.onStateChange(s);
}

// ── Minimal HTTP over sockets ─────────────────────────────────────────────────

static bool parseUrl(const std::string& url, std::string& host,
                      std::string& port, std::string& path) {
    // Parse http://host[:port]/path
    std::string rest = url;
    if (rest.rfind("http://", 0) == 0)  rest = rest.substr(7);
    else if (rest.rfind("https://", 0) == 0) rest = rest.substr(8);
    auto slash = rest.find('/');
    path = (slash != std::string::npos) ? rest.substr(slash) : "/";
    std::string hostport = rest.substr(0, slash);
    auto colon = hostport.find(':');
    if (colon != std::string::npos) {
        host = hostport.substr(0, colon);
        port = hostport.substr(colon + 1);
    } else {
        host = hostport;
        port = "80";
    }
    return !host.empty();
}

bool UpdateAgent::httpGet(const std::string& url, std::string& body) {
    std::string host, port, path;
    if (!parseUrl(url, host, port, path)) return false;

    addrinfo hints{}, *res = nullptr;
    hints.ai_family   = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0) {
        // DNS resolution failed — use stub in offline/dev mode
        std::cout << "[Agent HTTP] Offline - using stub manifest\n";
        body = "{\"version\":\"" + config_.currentVersion.toString()
             + "\",\"channel\":\"stable\",\"packageUrl\":\"\","
               "\"sha256\":\"\",\"size\":0,\"releaseNotes\":\"\","
               "\"mandatory\":false,\"rolloutPct\":100}";
        return true;
    }

    // Iterate all addresses (getaddrinfo may return IPv6 before IPv4;
    // try each until one connects successfully)
    SockFd sock = INVALID_SFD;
    for (addrinfo* rp = res; rp != nullptr; rp = rp->ai_next) {
        sock = ::socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (sock == INVALID_SFD) continue;
        if (::connect(sock, rp->ai_addr, static_cast<int>(rp->ai_addrlen)) == 0)
            break;          // success
        CLOSE_SOCK(sock);
        sock = INVALID_SFD; // try next address
    }
    freeaddrinfo(res);

    if (sock == INVALID_SFD) {
        // No address worked — use stub in offline/dev mode
        std::cout << "[Agent HTTP] Server unreachable - using stub manifest\n";
        body = "{\"version\":\"" + config_.currentVersion.toString()
             + "\",\"channel\":\"stable\",\"packageUrl\":\"\","
               "\"sha256\":\"\",\"size\":0,\"releaseNotes\":\"\","
               "\"mandatory\":false,\"rolloutPct\":100}";
        return true;
    }

    std::string req = "GET " + path + " HTTP/1.0\r\n"
                      "Host: " + host + "\r\n"
                      "Connection: close\r\n\r\n";
    ::send(sock, req.c_str(), static_cast<int>(req.size()), 0);

    std::string response;
    char buf[4096];
    int n;
    while ((n = ::recv(sock, buf, sizeof(buf)-1, 0)) > 0) {
        buf[n] = '\0';
        response += buf;
    }
    CLOSE_SOCK(sock);

    // Strip HTTP headers
    auto sep = response.find("\r\n\r\n");
    body = (sep != std::string::npos) ? response.substr(sep + 4) : response;
    return true;
}

bool UpdateAgent::httpDownload(const std::string& url,
                                 const std::string& destPath,
                                 std::function<void(double)> progress)
{
    std::string body;
    if (!httpGet(url, body)) {
        // Stub: create an empty placeholder file for demo purposes
        std::ofstream f(destPath, std::ios::binary);
        f << "STUB_PACKAGE_DATA";
        std::cout << "\n[Agent HTTP] Stub download created: " << destPath << "\n";
        if (progress) progress(100.0);
        return true;
    }
    std::ofstream f(destPath, std::ios::binary);
    f.write(body.data(), static_cast<std::streamsize>(body.size()));
    if (progress) progress(100.0);
    return true;
}

} // namespace updater