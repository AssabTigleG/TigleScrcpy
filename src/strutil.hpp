#pragma once

#include <windows.h>

namespace TigleScrcpy {

inline size_t StrLen(const wchar_t* s) {
    size_t n = 0;
    while (s && s[n] != L'\0') ++n;
    return n;
}

inline size_t StrLenA(const char* s) {
    size_t n = 0;
    while (s && s[n] != '\0') ++n;
    return n;
}

inline void StrCopy(wchar_t* dst, size_t dstCount, const wchar_t* src) {
    if (!dst || dstCount == 0) return;
    size_t i = 0;
    if (src) {
        while (src[i] != L'\0' && i + 1 < dstCount) {
            dst[i] = src[i];
            ++i;
        }
    }
    dst[i] = L'\0';
}

inline void StrCopyA(char* dst, size_t dstCount, const char* src) {
    if (!dst || dstCount == 0) return;
    size_t i = 0;
    if (src) {
        while (src[i] != '\0' && i + 1 < dstCount) {
            dst[i] = src[i];
            ++i;
        }
    }
    dst[i] = '\0';
}

inline bool StrEq(const wchar_t* a, const wchar_t* b) {
    if (!a || !b) return a == b;
    while (*a && *b) {
        if (*a != *b) return false;
        ++a;
        ++b;
    }
    return *a == *b;
}

inline wchar_t ToLowerW(wchar_t c) {
    return (c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c + (L'a' - L'A')) : c;
}

inline bool StrEqI(const wchar_t* a, const wchar_t* b) {
    if (!a || !b) return a == b;
    while (*a && *b) {
        if (ToLowerW(*a) != ToLowerW(*b)) return false;
        ++a;
        ++b;
    }
    return *a == *b;
}

inline bool EndsWithI(const wchar_t* s, const wchar_t* suffix) {
    size_t ls = StrLen(s);
    size_t lf = StrLen(suffix);
    if (lf > ls) return false;
    return StrEqI(s + (ls - lf), suffix);
}

inline int ParseInt(const wchar_t* s, bool* ok = nullptr) {
    if (ok) *ok = false;
    if (!s || *s == L'\0') return 0;
    int sign = 1;
    if (*s == L'-') { sign = -1; ++s; }
    else if (*s == L'+') { ++s; }
    if (*s < L'0' || *s > L'9') return 0;
    int val = 0;
    while (*s >= L'0' && *s <= L'9') {
        val = val * 10 + (*s - L'0');
        ++s;
    }
    if (ok) *ok = true;
    return val * sign;
}

inline unsigned int ParseBitrate(const wchar_t* s, bool* ok = nullptr) {
    if (ok) *ok = false;
    if (!s || *s == L'\0') return 0;
    unsigned int val = 0;
    if (*s < L'0' || *s > L'9') return 0;
    while (*s >= L'0' && *s <= L'9') {
        val = val * 10u + static_cast<unsigned int>(*s - L'0');
        ++s;
    }
    if (*s == L'M' || *s == L'm') {
        val *= 1000000u;
    } else if (*s == L'K' || *s == L'k') {
        val *= 1000u;
    }
    if (ok) *ok = (val > 0);
    return val;
}

inline int WideToUtf8(const wchar_t* src, char* dst, int dstBytes) {
    if (!src || !dst || dstBytes <= 0) return 0;
    int n = WideCharToMultiByte(CP_UTF8, 0, src, -1, dst, dstBytes, nullptr, nullptr);
    if (n <= 0) {
        dst[0] = '\0';
        return 0;
    }
    return n - 1;
}

inline int Utf8ToWide(const char* src, wchar_t* dst, int dstChars) {
    if (!src || !dst || dstChars <= 0) return 0;
    int n = MultiByteToWideChar(CP_UTF8, 0, src, -1, dst, dstChars);
    if (n <= 0) {
        dst[0] = L'\0';
        return 0;
    }
    return n - 1;
}

} // namespace TigleScrcpy
