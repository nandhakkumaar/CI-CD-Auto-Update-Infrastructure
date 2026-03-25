/**
 * @file main.cpp
 * @brief Update Server — entry point.
 *
 * Starts the update distribution server and registers an initial manifest.
 * In production, the manifest is written by the CI/CD pipeline after a
 * successful build (see .gitlab-ci.yml).
 *
 * Usage:
 *   updater-server --port 8080 --releases ./releases --version 2.0.0
 *
 * Test with curl:
 *   curl http://localhost:8080/manifest.json?channel=stable
 *   curl http://localhost:8080/health
 *   curl http://localhost:8080/admin/devices
 */

#include "UpdateServer.h"
#include <iostream>
#include <csignal>
#include <atomic>
#include <thread>
#include <chrono>
#include <cstdlib>
#include <filesystem>

using namespace std::chrono_literals;
namespace fs = std::filesystem;

static std::atomic<bool> g_stop{false};
static void onSignal(int) { g_stop = true; }

int main(int argc, char* argv[]) {
    std::signal(SIGINT,  onSignal);
    std::signal(SIGTERM, onSignal);

    // ── Defaults ──────────────────────────────────────────────────────────────
    uint16_t    port        = 8080;
    std::string releasesDir = "./releases";
    std::string version     = "2.0.0";
    std::string channel     = "stable";
    std::string packageUrl;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if      (a == "--port"        && i+1<argc) port        = static_cast<uint16_t>(std::stoi(argv[++i]));
        else if (a == "--releases"    && i+1<argc) releasesDir = argv[++i];
        else if (a == "--version"     && i+1<argc) version     = argv[++i];
        else if (a == "--channel"     && i+1<argc) channel     = argv[++i];
        else if (a == "--package-url" && i+1<argc) packageUrl  = argv[++i];
    }

    if (packageUrl.empty())
        packageUrl = "http://localhost:" + std::to_string(port)
                   + "/releases/app-" + version + ".tar.gz";

    fs::create_directories(releasesDir);

    // ── Build and register manifest ───────────────────────────────────────────
    updater::Manifest manifest;
    manifest.version        = updater::Version::parse(version);
    manifest.channel        = channel;
    manifest.packageUrl     = packageUrl;
    manifest.sha256         = ""; // fill with real hash in CI
    manifest.sizeBytes      = 0;
    manifest.releaseNotes   = "Released via CI/CD pipeline";
    manifest.mandatory      = false;
    manifest.rolloutPercent = 100;

    // ── Start server ──────────────────────────────────────────────────────────
    updater::UpdateServer server(port, releasesDir);
    server.setManifest(channel, manifest);

    if (!server.start()) {
        std::cerr << "[Server] Failed to start on port " << port << "\n";
        return 1;
    }

    std::cout << "\n╔══════════════════════════════════════╗\n"
              << "║       CI/CD Update Server             ║\n"
              << "╚══════════════════════════════════════╝\n"
              << "  Port        : " << port        << "\n"
              << "  Channel     : " << channel     << "\n"
              << "  Version     : " << version     << "\n"
              << "  Releases dir: " << releasesDir << "\n\n"
              << "Endpoints:\n"
              << "  GET  /manifest.json?channel=stable\n"
              << "  GET  /releases/<filename>\n"
              << "  POST /status\n"
              << "  GET  /admin/devices\n"
              << "  GET  /health\n\n"
              << "Press Ctrl+C to stop.\n\n";

    // Periodic device status dump
    std::thread reporter([&]() {
        while (!g_stop) {
            std::this_thread::sleep_for(30s);
            auto devs = server.deviceStatuses();
            if (devs.empty()) continue;
            std::cout << "\n[Server] Device status (" << devs.size() << " devices):\n";
            for (const auto& d : devs) {
                std::cout << "  " << d.deviceId
                          << " v" << d.installedVersion.toString()
                          << (d.lastUpdateSuccess ? " [OK]" : " [FAIL]")
                          << " — " << d.message << "\n";
            }
        }
    });

    while (!g_stop)
        std::this_thread::sleep_for(200ms);

    server.stop();
    reporter.join();
    std::cout << "[Server] Goodbye.\n";
    return 0;
}
