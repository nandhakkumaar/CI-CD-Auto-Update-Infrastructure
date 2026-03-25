#pragma once

// Minimize Windows header namespace pollution
#ifdef _WIN32
  #define WIN32_LEAN_AND_MEAN
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
#endif

/**
 * @file UpdateAgent.h
 * @brief The C++ update agent that runs on each managed device.
 *
 * Responsibilities:
 *  1. Poll the update server for a new manifest.
 *  2. Decide whether to apply the update (version check, rollout %).
 *  3. Download the update package to a temp location.
 *  4. Verify SHA-256 integrity.
 *  5. Apply the update atomically (backup → extract → swap → verify).
 *  6. Roll back automatically if the new version fails a health check.
 *  7. Report status back to the server.
 *
 * State machine:
 *   IDLE → CHECKING → DOWNLOADING → VERIFYING → APPLYING → VERIFYING_NEW
 *       → DONE (success) or ROLLING_BACK → IDLE (failure)
 */

#include "Version.h"
#include "Manifest.h"
#include <string>
#include <functional>
#include <atomic>
#include <thread>
#include <chrono>

namespace updater {

/**
 * @brief Agent configuration.
 */
struct AgentConfig {
    std::string serverUrl;             ///< Base URL of the update server
    std::string channel       = "stable";
    std::string installDir;            ///< Directory where the app is installed
    std::string backupDir;             ///< Staging / backup directory
    std::string deviceId;              ///< Unique ID of this device (for rollout %)
    Version     currentVersion;        ///< Currently installed version
    std::chrono::seconds pollInterval{300}; ///< How often to check (default 5min)
    int         maxRetries    = 3;
    bool        autoApply     = true;  ///< Apply updates without user prompt
};

/**
 * @brief Current state of the update agent.
 */
// The Windows SDK defines ERROR as 0 (via <winerror.h>).
// Temporarily suppress it around our enum so AgentState::ERROR is not
// mangled to AgentState::0 by the preprocessor.
#ifdef ERROR
  #pragma push_macro("ERROR")
  #undef ERROR
  #define UPDATER_RESTORE_ERROR_MACRO
#endif

enum class AgentState {
    IDLE,
    CHECKING,
    DOWNLOADING,
    VERIFYING,
    APPLYING,
    VERIFYING_NEW,
    ROLLING_BACK,
    DONE,
    ERROR        ///< Terminal error state
};

#ifdef UPDATER_RESTORE_ERROR_MACRO
  #pragma pop_macro("ERROR")
  #undef UPDATER_RESTORE_ERROR_MACRO
#endif

inline const char* toString(AgentState s) {
    switch (s) {
        case AgentState::IDLE:          return "IDLE";
        case AgentState::CHECKING:      return "CHECKING";
        case AgentState::DOWNLOADING:   return "DOWNLOADING";
        case AgentState::VERIFYING:     return "VERIFYING";
        case AgentState::APPLYING:      return "APPLYING";
        case AgentState::VERIFYING_NEW: return "VERIFYING_NEW";
        case AgentState::ROLLING_BACK:  return "ROLLING_BACK";
        case AgentState::DONE:          return "DONE";
        case AgentState::ERROR:         return "ERROR";
    }
    return "UNKNOWN";
}

/**
 * @brief Callbacks for agent lifecycle events.
 */
struct AgentCallbacks {
    std::function<void(const Manifest&)>      onUpdateAvailable;
    std::function<void(double pct)>           onDownloadProgress;
    std::function<void(const Version&)>       onApplySuccess;
    std::function<void(const std::string&)>   onError;
    std::function<void(AgentState)>           onStateChange;
};

/**
 * @brief The update agent.
 *
 * Usage:
 * @code
 *   AgentConfig cfg;
 *   cfg.serverUrl = "https://update.example.com";
 *   cfg.currentVersion = Version::parse("1.0.0");
 *   cfg.installDir = "/opt/myapp";
 *
 *   UpdateAgent agent(cfg, callbacks);
 *   agent.start();          // starts background polling
 *   agent.checkNow();       // trigger an immediate check
 *   // ...
 *   agent.stop();
 * @endcode
 */
class UpdateAgent {
public:
    UpdateAgent(AgentConfig config, AgentCallbacks callbacks = {});
    ~UpdateAgent();

    /// Start background polling thread.
    void start();

    /// Stop gracefully.
    void stop();

    /// Trigger an immediate check (non-blocking, runs in background).
    void checkNow();

    AgentState  state()          const { return state_; }
    Version     currentVersion() const { return config_.currentVersion; }

private:
    void pollLoop();
    bool runUpdateCycle();

    bool         fetchManifest(Manifest& out);
    bool         shouldApply(const Manifest& m) const;
    bool         downloadPackage(const Manifest& m, std::string& outPath);
    bool         verifySha256(const std::string& filePath,
                               const std::string& expected);
    bool         applyPackage(const std::string& pkgPath,
                               const Manifest& m);
    bool         verifyNewInstall(const Version& expected);
    bool         rollBack();
    void         reportStatus(bool success, const std::string& msg);
    void         setState(AgentState s);

    // HTTP helpers (minimal implementation using sockets)
    bool         httpGet(const std::string& url, std::string& body);
    bool         httpDownload(const std::string& url,
                               const std::string& destPath,
                               std::function<void(double)> progress);

    AgentConfig    config_;
    AgentCallbacks callbacks_;
    std::atomic<AgentState> state_{AgentState::IDLE};
    std::atomic<bool>       running_{false};
    std::atomic<bool>       checkRequested_{false};
    std::thread             pollThread_;
    std::string             backupPath_;
};

} // namespace updater