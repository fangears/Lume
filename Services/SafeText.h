#pragma once
#include <string_view>

namespace lume::text {

inline bool Control(wchar_t c) {
    return c < 32 || (c >= 127 && c <= 159) ||
           (c >= 0x2028 && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069);
}

inline bool ValidUtf16(std::wstring_view value) {
    for (size_t i = 0; i < value.size(); ++i) {
        const auto c = value[i];
        if (c >= 0xd800 && c <= 0xdbff) {
            if (i + 1 >= value.size() || value[i + 1] < 0xdc00 || value[i + 1] > 0xdfff) return false;
            ++i;
        } else if (c >= 0xdc00 && c <= 0xdfff) {
            return false;
        }
    }
    return true;
}

inline bool Safe(std::wstring_view value) {
    for (const auto c : value) if (Control(c)) return false;
    return ValidUtf16(value);
}

} // namespace lume::text
