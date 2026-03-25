/**
 * @file main.cpp
 * @brief Update Agent — entry point.
 *
 * Reads configuration from environment variables or command-line flags,
 * starts the polling agent, and runs until SIGINT/SIGTERM.
 *
 * Usage:
 *   updater-agent --server https://update.example.com \
 *                 --version 1.0.0                     \
 *                 --install-dir /opt/myapp            \
 *                 --device-id   device-001            \
 *                 --channel     stable                \
 *                 --interval    300
 *
 * Environment variable overrides (useful in Docker/CI):
 *   UPDATER_SERVER, UPDATER_VERSION, UPDATER_DEVICE_ID,
 *   UPDATER_CHANNEL, UPDATER_INSTALL_DIR
 */

#include "UpdateAgent.h"
#include <iostream>
#include <string>
#include <csignal>
#include <atomic>
#include <thread>
#include <chrono>
#include <cstdlib>

using namespace std::chrono_literals;

static std::atomic<bool> g_stop{false};
static void onSignal(int) { g_stop = true; }

static std::string getEnv(const char* name, const std::string& def = "") {
#pragma warning(push)
#pragma warning(disable: 4996)  // Suppress 'getenv': unsafe function warning on MSVC
    const char* v = std::getenv(name);
#pragma warning(pop)
    return v ? std::string(v) : def;
}

static void printUsage(const char* prog) {
    std::cout << "Usage: " << prog << " [options]\n\n"
              << "Options:\n"
              << "  --server     <url>   Update server base URL\n"
              << "  --version    <ver>   Current installed version (e.g. 1.0.0)\n"
              << "  --device-id  <id>    Unique device identifier\n"
              << "  --install-dir <dir>  Application install directory\n"
              << "  --backup-dir  <dir>  Staging/backup directory\n"
              << "  --channel    <name>  Release channel (stable/beta)\n"
              << "  --interval   <secs>  Poll interval in seconds (default 300)\n"
              << "  --no-auto           Do not apply updates automatically\n"
              << "  --check-once        Check once and exit\n"
              << "  --help              Show this help\n\n"
              << "Environment variables:\n"
              << "  UPDATER_SERVER, UPDATER_VERSION, UPDATER_DEVICE_ID,\n"
              << "  UPDATER_CHANNEL, UPDATER_INSTALL_DIR\n\n"
              << "Example:\n"
              << "  " << prog << " --server http://localhost:8080"
              << " --version 1.0.0 --device-id dev-001\n";
}

int main(int argc, char* argv[]) {
    std::signal(SIGINT,  onSignal);
    std::signal(SIGTERM, onSignal);

    // ── Defaults from environment ─────────────────────────────────────────────
    std::string serverUrl   = getEnv("UPDATER_SERVER",      "http://localhost:8080");
    std::string versionStr  = getEnv("UPDATER_VERSION",     "1.0.0");
    std::string deviceId    = getEnv("UPDATER_DEVICE_ID",   "device-001");
    std::string channel     = getEnv("UPDATER_CHANNEL",     "stable");
    std::string installDir  = getEnv("UPDATER_INSTALL_DIR", "./install");
    std::string backupDir   = "./backup";
    int         interval    = 300;
    bool        autoApply   = true;
    bool        checkOnce   = false;

    // ── Parse CLI args ────────────────────────────────────────────────────────
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if      (a == "--help"        || a == "-h") { printUsage(argv[0]); return 0; }
        else if (a == "--server"      && i+1<argc)  serverUrl  = argv[++i];
        else if (a == "--version"     && i+1<argc)  versionStr = argv[++i];
        else if (a == "--device-id"   && i+1<argc)  deviceId   = argv[++i];
        else if (a == "--install-dir" && i+1<argc)  installDir = argv[++i];
        else if (a == "--backup-dir"  && i+1<argc)  backupDir  = argv[++i];
        else if (a == "--channel"     && i+1<argc)  channel    = argv[++i];
        else if (a == "--interval"    && i+1<argc)  interval   = std::stoi(argv[++i]);
        else if (a == "--no-auto")                  autoApply  = false;
        else if (a == "--check-once")               checkOnce  = true;
        else { std::cerr << "Unknown option: " << a << "\n"; return 1; }
    }

    // ── Build config ──────────────────────────────────────────────────────────
    updater::AgentConfig cfg;
    cfg.serverUrl       = serverUrl;
    cfg.channel         = channel;
    cfg.installDir      = installDir;
    cfg.backupDir       = backupDir;
    cfg.deviceId        = deviceId;
    cfg.pollInterval    = std::chrono::seconds(interval);
    cfg.autoApply       = autoApply;

    try {
        cfg.currentVersion = updater::Version::parse(versionStr);
    } catch (const std::exception&) {
        std::cerr << "Invalid version string: " << versionStr << "\n";
        return 1;
    }

    // ── Callbacks ─────────────────────────────────────────────────────────────
    updater::AgentCallbacks cbs;
    cbs.onUpdateAvailable = [](const updater::Manifest& m) {
        std::cout << "\n[!] Update available: " << m.version.toString()
                  << " — " << m.releaseNotes << "\n\n";
    };
    cbs.onDownloadProgress = [](double pct) {
        std::cout << "\r    Downloading: " << static_cast<int>(pct) << "%   "
                  << std::flush;
    };
    cbs.onApplySuccess = [](const updater::Version& v) {
        std::cout << "\n[✓] Successfully updated to " << v.toString() << "\n";
    };
    cbs.onError = [](const std::string& err) {
        std::cerr << "\n[✗] Error: " << err << "\n";
    };
    cbs.onStateChange = [](updater::AgentState s) {
        (void)s; // state already printed in agent
    };

    // ── Banner ────────────────────────────────────────────────────────────────
    std::cout << "╔══════════════════════════════════════╗\n"
              << "║         CI/CD Update Agent            ║\n"
              << "╚══════════════════════════════════════╝\n"
              << "  Server     : " << serverUrl       << "\n"
              << "  Device     : " << deviceId        << "\n"
              << "  Channel    : " << channel         << "\n"
              << "  Version    : " << versionStr      << "\n"
              << "  Install dir: " << installDir      << "\n"
              << "  Poll every : " << interval        << "s\n"
              << "  Auto-apply : " << (autoApply ? "yes" : "no") << "\n\n";

    // ── Run ───────────────────────────────────────────────────────────────────
    updater::UpdateAgent agent(cfg, cbs);
    agent.start();

    if (checkOnce) {
        // Single check, wait for it to complete, then exit
        agent.checkNow();
        std::this_thread::sleep_for(30s);
        agent.stop();
        return 0;
    }

    std::cout << "Running. Press Ctrl+C to stop.\n\n";
    while (!g_stop)
        std::this_thread::sleep_for(200ms);

    agent.stop();
    return 0;
}
