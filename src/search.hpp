#pragma once
#include <string>
#include <string_view>

namespace repaste {
// Prototype normalization only; full Unicode case folding remains to be validated.
inline std::wstring normalize(std::wstring_view text) {
    std::wstring result;
    result.reserve(text.size());
    for (wchar_t c : text) {
        if (c == L'\u200c') continue;
        if (c == L'\u064a' || c == L'\u0649') c = L'\u06cc';
        if (c == L'\u0643') c = L'\u06a9';
        if (c >= L'A' && c <= L'Z') c += L'a' - L'A';
        result.push_back(c);
    }
    return result;
}

inline bool matches(std::wstring_view value, std::wstring_view query) {
    return normalize(value).find(normalize(query)) != std::wstring::npos;
}
}
