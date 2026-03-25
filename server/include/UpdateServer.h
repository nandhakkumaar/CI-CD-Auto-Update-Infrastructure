#pragma once
/**
 * @file UpdateServer.h
 * @brief Lightweight HTTP update server.
 *
 * Serves:
 *   GET /manifest.json?channel=<ch>   — latest manifest for a channel
 *   GET /releases/<file>              — package file download
 *   POST /status                      — device status reporting
 *   GET /admin/devices                — list of reporting devices
 *
 * Uses the same cross-platform socket code as the agent.
 * For production, replace with a proper HTTP server framework
 * (e.g. cpp-httplib, Crow, or nginx as a frontend).
 */

#include "Manifest.h"
#include <string>
#include <unordered_map>
#include <vector>
#include <mutex>
#include <thread>
#include <atomic>
#include <functional>
#include <chrono>

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <winsock2.h>
  using SockFd = SOCKET;
  #define INVALID_SFD INVALID_SOCKET
#else
  using SockFd = int;
  #define INVALID_SFD (-1)
#endif

namespace updater {

/**
 * @brief Status report received from a device agent.
 */
struct DeviceStatus {
    std::string deviceId;
    Version     installedVersion;
    bool        lastUpdateSuccess = false;
    std::string message;
    std::chrono::system_clock::time_point reportedAt;
};

/**
 * @brief The update distribution server.
 */
class UpdateServer {
public:
    explicit UpdateServer(uint16_t port = 8080,
                          const std::string& releasesDir = "releases");
    ~UpdateServer();

    /// Register the manifest for a channel (e.g. "stable", "beta").
    void setManifest(const std::string& channel, const Manifest& m);

    /// Get all manifests currently registered.
    std::unordered_map<std::string, Manifest> manifests() const;

    /// Get the last-known status of all reporting devices.
    std::vector<DeviceStatus> deviceStatuses() const;

    bool start();
    void stop();

    uint16_t port() const { return port_; }

private:
    void acceptLoop();
    void handleClient(SockFd sock);
    std::string handleRequest(const std::string& method,
                               const std::string& path,
                               const std::string& body);
    std::string serveFile(const std::string& filePath);
    void        parseStatus(const std::string& body);
    std::string buildDevicesJson() const;

    static std::string httpOk(const std::string& body,
                               const std::string& contentType = "application/json");
    static std::string httpNotFound(const std::string& msg = "Not found");
    static std::string httpError(const std::string& msg);

    uint16_t    port_;
    std::string releasesDir_;

    std::unordered_map<std::string, Manifest> manifests_;
    std::unordered_map<std::string, DeviceStatus> devices_;
    mutable std::mutex dataLock_;

    SockFd            listenSock_ = INVALID_SFD;
    std::atomic<bool> running_    = false;
    std::thread       acceptThread_;
    std::vector<std::thread> clientThreads_;
    std::mutex        threadsMutex_;
};

} // namespace updater