#pragma once
/**
 * @file Manifest.h
 * @brief Update manifest — describes a release package.
 *
 * The update server publishes a manifest.json file that agents poll
 * periodically. The manifest tells the agent what the latest version is,
 * where to download the package, and how to verify its integrity.
 *
 * Example manifest.json:
 * {
 *   "version":     "2.1.0",
 *   "channel":     "stable",
 *   "packageUrl":  "https://update.example.com/releases/app-2.1.0.tar.gz",
 *   "sha256":      "abc123...",
 *   "size":        10485760,
 *   "releaseNotes":"Bug fixes and performance improvements",
 *   "mandatory":   false,
 *   "rolloutPct":  100
 * }
 */

#include "Version.h"
#include <string>
#include <cstdint>

namespace updater {

/**
 * @brief Parsed representation of the server manifest.
 */
struct Manifest {
    Version     version;
    std::string channel       = "stable";
    std::string packageUrl;
    std::string sha256;
    std::uint64_t sizeBytes   = 0;
    std::string releaseNotes;
    bool        mandatory     = false;
    int         rolloutPercent = 100; ///< 0–100, for staged rollouts

    /**
     * @brief Parse a Manifest from a JSON string.
     *
     * Uses hand-rolled extraction to avoid a JSON library dependency.
     * Replace with nlohmann/json for production robustness.
     */
    static Manifest fromJson(const std::string& json);

    /// Serialize to JSON string.
    std::string toJson() const;
};

} // namespace updater
