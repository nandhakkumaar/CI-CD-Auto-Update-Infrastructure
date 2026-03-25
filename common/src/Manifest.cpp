/**
 * @file Manifest.cpp
 * @brief Manifest JSON serialisation / deserialisation.
 */

#include "Manifest.h"
#include <sstream>
#include <stdexcept>

namespace updater {

// Minimal JSON field extractor (no external library required)
static std::string jsonString(const std::string& json, const std::string& key) {
    const std::string needle = "\"" + key + "\"";
    auto pos = json.find(needle);
    if (pos == std::string::npos) return {};
    pos = json.find(':', pos);
    if (pos == std::string::npos) return {};
    pos = json.find('"', pos);
    if (pos == std::string::npos) return {};
    ++pos;
    auto end = json.find('"', pos);
    if (end == std::string::npos) return {};
    return json.substr(pos, end - pos);
}

static long long jsonInt(const std::string& json, const std::string& key,
                          long long def = 0)
{
    const std::string needle = "\"" + key + "\"";
    auto pos = json.find(needle);
    if (pos == std::string::npos) return def;
    pos = json.find(':', pos);
    if (pos == std::string::npos) return def;
    ++pos;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t')) ++pos;
    try { return std::stoll(json.substr(pos)); }
    catch (...) { return def; }
}

static bool jsonBool(const std::string& json, const std::string& key,
                      bool def = false)
{
    const std::string needle = "\"" + key + "\"";
    auto pos = json.find(needle);
    if (pos == std::string::npos) return def;
    pos = json.find(':', pos);
    if (pos == std::string::npos) return def;
    ++pos;
    while (pos < json.size() && json[pos] == ' ') ++pos;
    if (json.substr(pos, 4) == "true")  return true;
    if (json.substr(pos, 5) == "false") return false;
    return def;
}

Manifest Manifest::fromJson(const std::string& json) {
    Manifest m;
    const std::string vstr = jsonString(json, "version");
    if (vstr.empty())
        throw std::runtime_error("Manifest missing 'version' field");
    m.version        = Version::parse(vstr);
    m.channel        = jsonString(json, "channel");
    m.packageUrl     = jsonString(json, "packageUrl");
    m.sha256         = jsonString(json, "sha256");
    m.sizeBytes      = static_cast<std::uint64_t>(jsonInt(json, "size"));
    m.releaseNotes   = jsonString(json, "releaseNotes");
    m.mandatory      = jsonBool(json, "mandatory");
    m.rolloutPercent = static_cast<int>(jsonInt(json, "rolloutPct", 100));
    return m;
}

std::string Manifest::toJson() const {
    std::ostringstream ss;
    ss << "{\n"
       << "  \"version\":     \"" << version.toString()  << "\",\n"
       << "  \"channel\":     \"" << channel              << "\",\n"
       << "  \"packageUrl\":  \"" << packageUrl           << "\",\n"
       << "  \"sha256\":      \"" << sha256               << "\",\n"
       << "  \"size\":        "   << sizeBytes            << ",\n"
       << "  \"releaseNotes\":\"" << releaseNotes         << "\",\n"
       << "  \"mandatory\":   "   << (mandatory ? "true":"false") << ",\n"
       << "  \"rolloutPct\":  "   << rolloutPercent       << "\n"
       << "}\n";
    return ss.str();
}

} // namespace updater
