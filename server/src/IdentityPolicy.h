// Checks for NEW identities (account, room, server name). Applies to new names only: existing
// accounts, their keys and sign-ins do not change, no name is normalized and stored. Not applied to chat text.
#pragma once

#include "UnicodeTables.h"

#include <algorithm>
#include <string>

namespace identity {

// Strict UTF-8 decoding: overlong encodings, surrogates and out-of-range values are rejected.
inline bool decode(const std::string& s, std::u32string& out) {
    out.clear();
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        const int extra = c < 0x80 ? 0 : (c >> 5) == 0x6 ? 1 : (c >> 4) == 0xE ? 2 : (c >> 3) == 0x1E ? 3 : -1;
        if (extra < 0 || i + extra >= s.size()) return false;
        char32_t cp = extra == 0 ? c : c & (0x3F >> extra);
        for (int k = 1; k <= extra; ++k) {
            const unsigned char n = static_cast<unsigned char>(s[i + k]);
            if ((n >> 6) != 0x2) return false;
            cp = (cp << 6) | (n & 0x3F);
        }
        static constexpr char32_t kMin[] = {0, 0x80, 0x800, 0x10000};
        if (cp < kMin[extra] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
        out += cp;
        i += extra + 1;
    }
    return true;
}

// Direction controls and invisible characters that are never legitimate in a name. ZWNJ/ZWJ, variation
// selectors and tag characters are judged separately by context.
inline bool forbidden(char32_t c) {
    return c < 0x20 || (c >= 0x7F && c <= 0x9F) || c == 0x00A0 || c == 0x00AD || c == 0x034F || c == 0x061C ||
           c == 0x115F || c == 0x1160 || c == 0x1680 || c == 0x17B4 || c == 0x17B5 || (c >= 0x180B && c <= 0x180F) ||
           (c >= 0x2000 && c <= 0x200B) || c == 0x200E || c == 0x200F || (c >= 0x2028 && c <= 0x202F) ||
           (c >= 0x205F && c <= 0x206F) || c == 0x2800 || c == 0x3164 || c == 0xFEFF || c == 0xFFA0 ||
           (c >= 0xFFF0 && c <= 0xFFFC) || (c >= 0xE000 && c <= 0xF8FF) || (c & 0xFFFE) == 0xFFFE ||
           (c >= 0xFDD0 && c <= 0xFDEF) || (c >= 0x1D173 && c <= 0x1D17A) || c >= 0xF0000;
}

inline bool isVirama(char32_t c) {
    for (char32_t v : {0x094D, 0x09CD, 0x0A4D, 0x0ACD, 0x0B4D, 0x0BCD, 0x0C4D, 0x0CCD, 0x0D4D, 0x0DCA, 0x1039})
        if (c == v) return true;
    return false;
}

// Characters that may neighbour ZWNJ/ZWJ and variation selectors: scripts other than ASCII/Latin/Greek/Cyrillic, and emoji.
inline bool joinable(char32_t c) {
    return c >= 0x0590 && !(c >= 0x1E00 && c <= 0x1FFF) && c != 0x200C && c != 0x200D && c != 0x3000 && !forbidden(c);
}

// Empty result: the name is acceptable. Otherwise the reason to show the user.
inline std::string check(const std::string& name) {
    static const char* const kHidden = "Ad görünmez ya da yazı yönünü değiştiren karakter içeremez";
    std::u32string s;
    if (!decode(name, s) || s.empty()) return "Ad geçerli bir metin değil";
    bool flag = false;   // flag tag sequence starting with 🏴
    for (size_t i = 0; i < s.size(); ++i) {
        const char32_t c = s[i], prev = i ? s[i - 1] : 0, next = i + 1 < s.size() ? s[i + 1] : 0;
        if (c >= 0xE0000 && c <= 0xE0FFF) {
            if (c >= 0xE0100 && c <= 0xE01EF && prev >= 0x2E80) continue;   // CJK ideographic variation selector
            if (flag && c >= 0xE0020 && c <= 0xE007F) { flag = c != 0xE007F; continue; }
            return kHidden;
        }
        flag = c == 0x1F3F4;
        if (c == 0x200C || c == 0x200D) {
            if (i && joinable(prev) && (next ? joinable(next) : isVirama(prev))) continue;
            return kHidden;
        }
        if (c >= 0xFE00 && c <= 0xFE0F) {
            if (i && (joinable(prev) || next == 0x20E3 || prev == 0x00A9 || prev == 0x00AE)) continue;
            return kHidden;
        }
        if (forbidden(c) || (c == 0x3000 && (i == 0 || !next))) return kHidden;
    }
    return {};
}

namespace detail {
template <class T, size_t N>
const T* find(const T (&table)[N], char32_t cp) {
    const T* it = std::lower_bound(table, table + N, cp, [](const T& e, char32_t v) { return e.cp < v; });
    return it != table + N && it->cp == cp ? it : nullptr;
}

inline void decompose(char32_t c, std::u32string& out) {
    if (c >= 0xAC00 && c <= 0xD7A3) {   // Hangul
        const char32_t i = c - 0xAC00;
        out += char32_t(0x1100 + i / 588);
        out += char32_t(0x1161 + (i % 588) / 28);
        if (i % 28) out += char32_t(0x11A7 + i % 28);
    } else if (const auto* d = find(tables::kDecomp, c)) {
        decompose(d->first, out);
        if (d->second) decompose(d->second, out);
    } else {
        out += c;
    }
}

// Cyrillic/Greek letters that look exactly like Latin ones (for collision comparison only; no script is banned)
inline char32_t lookalike(char32_t c) {
    static constexpr struct { char32_t from, to; } kMap[] = {
        {0x0391, U'A'}, {0x0392, U'B'}, {0x0395, U'E'}, {0x0396, U'Z'}, {0x0397, U'H'}, {0x0399, U'I'},
        {0x039A, U'K'}, {0x039C, U'M'}, {0x039D, U'N'}, {0x039F, U'O'}, {0x03A1, U'P'}, {0x03A4, U'T'},
        {0x03A5, U'Y'}, {0x03A7, U'X'}, {0x03BF, U'o'}, {0x0405, U'S'}, {0x0406, U'I'}, {0x0408, U'J'},
        {0x0410, U'A'}, {0x0412, U'B'}, {0x0415, U'E'}, {0x041A, U'K'}, {0x041C, U'M'}, {0x041D, U'H'},
        {0x041E, U'O'}, {0x0420, U'P'}, {0x0421, U'C'}, {0x0422, U'T'}, {0x0423, U'Y'}, {0x0425, U'X'},
        {0x0430, U'a'}, {0x0435, U'e'}, {0x043E, U'o'}, {0x0440, U'p'}, {0x0441, U'c'}, {0x0443, U'y'},
        {0x0445, U'x'}, {0x0455, U's'}, {0x0456, U'i'}, {0x0458, U'j'}, {0x04BB, U'h'}, {0x0501, U'd'},
        {0x051B, U'q'}, {0x051D, U'w'}};
    if (c >= 0xFF01 && c <= 0xFF5E) return c - 0xFEE0;   // full width
    for (const auto& m : kMap)
        if (m.from == c) return m.to;
    return c;
}
}  // namespace detail

// Comparison key: NFD + lower case + look-alike mapping. Not stored, not an account key.
inline std::u32string skeleton(const std::string& name) {
    std::u32string s, out;
    if (!decode(name, s)) return out;
    for (char32_t c : s) {
        if (c == 0x200C || c == 0x200D || (c >= 0xFE00 && c <= 0xFE0F)) continue;
        detail::decompose(c, out);
    }
    for (char32_t& c : out) {
        c = detail::lookalike(c);
        if (const auto* l = detail::find(tables::kLower, c)) c = l->to;
    }
    // canonical ordering: combining mark runs are sorted stably by class
    const auto cls = [](char32_t c) { const auto* e = detail::find(tables::kClass, c); return e ? int(e->ccc) : 0; };
    for (size_t i = 1; i < out.size(); ++i)
        for (size_t k = i; k > 0 && cls(out[k]) && cls(out[k - 1]) > cls(out[k]); --k) std::swap(out[k - 1], out[k]);
    return out;
}

}  // namespace identity
