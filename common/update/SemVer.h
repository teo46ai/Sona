#pragma once
// SemVer 2.0 parsing and comparison (no Qt). String ordering is NOT used.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sona::update {

struct SemVer {
    uint32_t major = 0, minor = 0, patch = 0;
    std::vector<std::string> pre;   // pre-release identifiers; empty means a stable release
    // build metadata (+...) is validated but not part of the ordering

    static std::optional<SemVer> parse(std::string_view s) {
        if (s.empty() || s.size() > 64) return std::nullopt;
        SemVer v;
        size_t i = 0;
        auto number = [&](uint32_t& out) {
            const size_t start = i;
            uint64_t n = 0;
            while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
                n = n * 10 + uint64_t(s[i] - '0');
                if (n > 0xFFFFFFu) return false;
                ++i;
            }
            if (i == start || (i - start > 1 && s[start] == '0')) return false;
            out = uint32_t(n);
            return true;
        };
        if (!number(v.major) || i >= s.size() || s[i++] != '.') return std::nullopt;
        if (!number(v.minor) || i >= s.size() || s[i++] != '.') return std::nullopt;
        if (!number(v.patch)) return std::nullopt;
        auto identifiers = [&](std::vector<std::string>* out, bool noLeadingZero) {
            for (;;) {
                const size_t start = i;
                bool digits = true;
                while (i < s.size()) {
                    const char c = s[i];
                    const bool d = c >= '0' && c <= '9';
                    const bool a = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-';
                    if (!d && !a) break;
                    digits = digits && d;
                    ++i;
                }
                if (i == start) return false;
                if (noLeadingZero && digits && i - start > 1 && s[start] == '0') return false;
                if (out) out->emplace_back(s.substr(start, i - start));
                if (i < s.size() && s[i] == '.') { ++i; continue; }
                return true;
            }
        };
        if (i < s.size() && s[i] == '-') { ++i; if (!identifiers(&v.pre, true)) return std::nullopt; }
        if (i < s.size() && s[i] == '+') { ++i; if (!identifiers(nullptr, false)) return std::nullopt; }
        if (i != s.size()) return std::nullopt;
        return v;
    }

    // <0: a is older, 0: equal precedence, >0: a is newer
    static int compare(const SemVer& a, const SemVer& b) {
        if (a.major != b.major) return a.major < b.major ? -1 : 1;
        if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
        if (a.patch != b.patch) return a.patch < b.patch ? -1 : 1;
        if (a.pre.empty() || b.pre.empty()) {
            if (a.pre.empty() && b.pre.empty()) return 0;
            return a.pre.empty() ? 1 : -1;   // stable > pre-release
        }
        auto numeric = [](const std::string& x) { return x.find_first_not_of("0123456789") == std::string::npos; };
        for (size_t k = 0; k < a.pre.size() && k < b.pre.size(); ++k) {
            const std::string &x = a.pre[k], &y = b.pre[k];
            if (x == y) continue;
            const bool nx = numeric(x), ny = numeric(y);
            if (nx && ny) {
                if (x.size() != y.size()) return x.size() < y.size() ? -1 : 1;
                return x < y ? -1 : 1;
            }
            if (nx != ny) return nx ? -1 : 1;   // numeric < alphanumeric
            return x < y ? -1 : 1;
        }
        if (a.pre.size() == b.pre.size()) return 0;
        return a.pre.size() < b.pre.size() ? -1 : 1;
    }
};

}  // namespace sona::update
