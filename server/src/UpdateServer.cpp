/**
 * @file UpdateServer.cpp
 * @brief Lightweight update distribution server implementation.
 */

// Must come before every #include on Windows
#ifdef _WIN32
  #define WIN32_LEAN_AND_MEAN
  #define NOMINMAX
#endif

#include "UpdateServer.h"
#include <iostream>
#include <fstream>
#include <sstream>
#include <filesystem>
#include <algorithm>
#include <cstring>

#ifdef _WIN32
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #pragma comment(lib,"ws2_32.lib")
  #ifdef ERROR
    #undef ERROR  // <winerror.h> defines ERROR as 0; kill it
  #endif
  #define CLOSE_SOCK(s) closesocket(s)
#else
  #include <sys/socket.h>
  #include <netinet/in.h>
  #include <arpa/inet.h>
  #include <unistd.h>
  #define CLOSE_SOCK(s) ::close(s)
#endif

namespace fs = std::filesystem;

namespace updater {

// ── Constructor / Destructor ──────────────────────────────────────────────────

UpdateServer::UpdateServer(uint16_t port, const std::string& releasesDir)
    : port_(port), releasesDir_(releasesDir)
{
#ifdef _WIN32
    WSADATA wsa{}; WSAStartup(MAKEWORD(2,2), &wsa);
#endif
}

UpdateServer::~UpdateServer() {
    stop();
#ifdef _WIN32
    WSACleanup();
#endif
}

// ── Manifest management ───────────────────────────────────────────────────────

void UpdateServer::setManifest(const std::string& channel, const Manifest& m) {
    std::lock_guard<std::mutex> lk(dataLock_);
    manifests_[channel] = m;
    std::cout << "[Server] Manifest set — channel=" << channel
              << " version=" << m.version.toString() << "\n";
}

std::unordered_map<std::string, Manifest> UpdateServer::manifests() const {
    std::lock_guard<std::mutex> lk(dataLock_);
    return manifests_;
}

std::vector<DeviceStatus> UpdateServer::deviceStatuses() const {
    std::lock_guard<std::mutex> lk(dataLock_);
    std::vector<DeviceStatus> v;
    v.reserve(devices_.size());
    for (const auto& [_, ds] : devices_) v.push_back(ds);
    return v;
}

// ── start / stop ──────────────────────────────────────────────────────────────

bool UpdateServer::start() {
    listenSock_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listenSock_ == INVALID_SFD) return false;

    int opt = 1;
#ifdef _WIN32
    ::setsockopt(listenSock_, SOL_SOCKET, SO_REUSEADDR,
                 reinterpret_cast<const char*>(&opt), sizeof(opt));
#else
    ::setsockopt(listenSock_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
#endif

    sockaddr_in addr{};
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port        = htons(port_);

    if (::bind(listenSock_,
               reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0
        || ::listen(listenSock_, 64) < 0) {
        CLOSE_SOCK(listenSock_);
        return false;
    }

    running_      = true;
    acceptThread_ = std::thread(&UpdateServer::acceptLoop, this);
    std::cout << "[Server] Listening on port " << port_ << "\n";
    return true;
}

void UpdateServer::stop() {
    running_ = false;
    if (listenSock_ != INVALID_SFD) {
        CLOSE_SOCK(listenSock_);
        listenSock_ = INVALID_SFD;
    }
    if (acceptThread_.joinable()) acceptThread_.join();
    std::lock_guard<std::mutex> lk(threadsMutex_);
    for (auto& t : clientThreads_)
        if (t.joinable()) t.join();
}

// ── Accept loop ───────────────────────────────────────────────────────────────

void UpdateServer::acceptLoop() {
    while (running_) {
        sockaddr_in caddr{};
#ifdef _WIN32
        int addrLen = sizeof(caddr);
#else
        socklen_t addrLen = sizeof(caddr);
#endif
        SockFd csock = ::accept(listenSock_,
                                reinterpret_cast<sockaddr*>(&caddr), &addrLen);
        if (csock == INVALID_SFD) { if (running_) continue; break; }

        std::lock_guard<std::mutex> lk(threadsMutex_);
        clientThreads_.emplace_back(&UpdateServer::handleClient, this, csock);
    }
}

// ── Request handling ──────────────────────────────────────────────────────────

void UpdateServer::handleClient(SockFd sock) {
    char buf[8192] = {};
    int  n = ::recv(sock, buf, sizeof(buf)-1, 0);
    if (n <= 0) { CLOSE_SOCK(sock); return; }

    std::string req(buf, n);

    // Parse first line: "METHOD /path HTTP/1.x"
    std::istringstream ss(req);
    std::string method, path, proto;
    ss >> method >> path >> proto;

    // Extract body (after \r\n\r\n)
    std::string body;
    auto sep = req.find("\r\n\r\n");
    if (sep != std::string::npos) body = req.substr(sep + 4);

    std::string response = handleRequest(method, path, body);
    ::send(sock, response.c_str(), static_cast<int>(response.size()), 0);
    CLOSE_SOCK(sock);
}

std::string UpdateServer::handleRequest(const std::string& method,
                                          const std::string& rawPath,
                                          const std::string& body)
{
    // Strip query string for routing
    std::string path = rawPath;
    std::string query;
    auto qpos = path.find('?');
    if (qpos != std::string::npos) {
        query = path.substr(qpos + 1);
        path  = path.substr(0, qpos);
    }

    // ── GET /manifest.json ────────────────────────────────────────────────────
    if (method == "GET" && path == "/manifest.json") {
        // Extract channel from query string
        std::string ch = "stable";
        auto cpos = query.find("channel=");
        if (cpos != std::string::npos) {
            ch = query.substr(cpos + 8);
            auto amp = ch.find('&');
            if (amp != std::string::npos) ch = ch.substr(0, amp);
        }

        std::lock_guard<std::mutex> lk(dataLock_);
        auto it = manifests_.find(ch);
        if (it == manifests_.end())
            return httpNotFound("No manifest for channel: " + ch);

        std::cout << "[Server] Serving manifest for channel=" << ch << "\n";
        return httpOk(it->second.toJson());
    }

    // ── GET /releases/<filename> ──────────────────────────────────────────────
    if (method == "GET" && path.rfind("/releases/", 0) == 0) {
        const std::string filename = path.substr(10); // strip "/releases/"
        const std::string filepath = releasesDir_ + "/" + filename;
        return serveFile(filepath);
    }

    // ── POST /status ──────────────────────────────────────────────────────────
    if (method == "POST" && path == "/status") {
        parseStatus(body);
        return httpOk("{\"ok\":true}");
    }

    // ── GET /admin/devices ────────────────────────────────────────────────────
    if (method == "GET" && path == "/admin/devices") {
        return httpOk(buildDevicesJson());
    }

    // ── GET /health ───────────────────────────────────────────────────────────
    if (method == "GET" && path == "/health") {
        return httpOk("{\"status\":\"ok\"}");
    }

    return httpNotFound("Unknown endpoint: " + path);
}

std::string UpdateServer::serveFile(const std::string& filePath) {
    std::ifstream f(filePath, std::ios::binary);
    if (!f.is_open()) return httpNotFound("File not found: " + filePath);

    f.seekg(0, std::ios::end);
    std::size_t size = static_cast<std::size_t>(f.tellg());
    f.seekg(0, std::ios::beg);

    std::string data(size, '\0');
    f.read(data.data(), static_cast<std::streamsize>(size));

    std::ostringstream resp;
    resp << "HTTP/1.0 200 OK\r\n"
         << "Content-Type: application/octet-stream\r\n"
         << "Content-Length: " << size << "\r\n\r\n";
    resp.write(data.data(), static_cast<std::streamsize>(size));

    std::cout << "[Server] Serving file: " << filePath
              << " (" << size << " bytes)\n";
    return resp.str();
}

void UpdateServer::parseStatus(const std::string& body) {
    // Simple field extraction
    auto extract = [&](const std::string& key) -> std::string {
        const std::string needle = "\"" + key + "\":\"";
        auto pos = body.find(needle);
        if (pos == std::string::npos) return {};
        pos += needle.size();
        auto end = body.find('"', pos);
        return end != std::string::npos ? body.substr(pos, end-pos) : std::string{};
    };

    DeviceStatus ds;
    ds.deviceId    = extract("device");
    ds.message     = extract("message");
    ds.reportedAt  = std::chrono::system_clock::now();
    const std::string success = extract("success");
    ds.lastUpdateSuccess = (success == "true");
    try {
        ds.installedVersion = Version::parse(extract("version"));
    } catch (...) {}

    if (!ds.deviceId.empty()) {
        std::lock_guard<std::mutex> lk(dataLock_);
        devices_[ds.deviceId] = ds;
        std::cout << "[Server] Status from " << ds.deviceId
                  << ": " << ds.message << "\n";
    }
}

std::string UpdateServer::buildDevicesJson() const {
    std::lock_guard<std::mutex> lk(dataLock_);
    std::ostringstream ss;
    ss << "{\n  \"devices\": [\n";
    bool first = true;
    for (const auto& [id, ds] : devices_) {
        if (!first) ss << ",\n";
        ss << "    {\"id\":\"" << id
           << "\",\"version\":\"" << ds.installedVersion.toString()
           << "\",\"success\":" << (ds.lastUpdateSuccess ? "true" : "false")
           << ",\"message\":\"" << ds.message << "\"}";
        first = false;
    }
    ss << "\n  ]\n}\n";
    return ss.str();
}

// ── HTTP response helpers ─────────────────────────────────────────────────────

std::string UpdateServer::httpOk(const std::string& body,
                                   const std::string& contentType) {
    std::ostringstream ss;
    ss << "HTTP/1.0 200 OK\r\n"
       << "Content-Type: " << contentType << "\r\n"
       << "Content-Length: " << body.size() << "\r\n"
       << "Access-Control-Allow-Origin: *\r\n"
       << "\r\n" << body;
    return ss.str();
}

std::string UpdateServer::httpNotFound(const std::string& msg) {
    const std::string body = "{\"error\":\"" + msg + "\"}";
    std::ostringstream ss;
    ss << "HTTP/1.0 404 Not Found\r\n"
       << "Content-Type: application/json\r\n"
       << "Content-Length: " << body.size() << "\r\n\r\n" << body;
    return ss.str();
}

std::string UpdateServer::httpError(const std::string& msg) {
    const std::string body = "{\"error\":\"" + msg + "\"}";
    std::ostringstream ss;
    ss << "HTTP/1.0 500 Internal Server Error\r\n"
       << "Content-Type: application/json\r\n"
       << "Content-Length: " << body.size() << "\r\n\r\n" << body;
    return ss.str();
}

} // namespace updater