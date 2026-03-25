#pragma once
/**
 * @file Version.h
 * @brief Semantic version representation and comparison.
 *
 * Follows Semantic Versioning 2.0 (semver.org): MAJOR.MINOR.PATCH
 * Supports parsing from string and lexicographic comparison.
 */

#include <string>
#include <stdexcept>
#include <tuple>
#include <sstream>

namespace updater {

struct Version {
    int major = 0;
    int minor = 0;
    int patch = 0;

    Version() = default;
    Version(int maj, int min, int pat)
        : major(maj), minor(min), patch(pat) {}

    /**
     * @brief Parse from string "MAJOR.MINOR.PATCH".
     * @throws std::invalid_argument on malformed input.
     */
    static Version parse(const std::string& s) {
        Version v;
        char dot1, dot2;
        std::istringstream ss(s);
        if (!(ss >> v.major >> dot1 >> v.minor >> dot2 >> v.patch)
            || dot1 != '.' || dot2 != '.')
            throw std::invalid_argument("Invalid version: " + s);
        return v;
    }

    std::string toString() const {
        return std::to_string(major) + "."
             + std::to_string(minor) + "."
             + std::to_string(patch);
    }

    bool operator==(const Version& o) const { return tie() == o.tie(); }
    bool operator!=(const Version& o) const { return !(*this == o); }
    bool operator< (const Version& o) const { return tie() <  o.tie(); }
    bool operator<=(const Version& o) const { return tie() <= o.tie(); }
    bool operator> (const Version& o) const { return tie() >  o.tie(); }
    bool operator>=(const Version& o) const { return tie() >= o.tie(); }

private:
    std::tuple<int,int,int> tie() const {
        return std::make_tuple(major, minor, patch);
    }
};

} // namespace updater
