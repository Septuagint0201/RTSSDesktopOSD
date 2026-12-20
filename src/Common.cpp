#include "Common.h"

#include <cstdarg>
#include <cwchar>
#include <cwctype>

std::wstring ToWide(std::string_view s, UINT codepage) {
    if (s.empty()) return {};
    const int len = static_cast<int>(s.size());
    int n = MultiByteToWideChar(codepage, 0, s.data(), len, nullptr, 0);
    if (n <= 0 && codepage != CP_ACP) {
        codepage = CP_ACP;  // unknown code page in settings: fall back to the system one
        n = MultiByteToWideChar(codepage, 0, s.data(), len, nullptr, 0);
    }
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(codepage, 0, s.data(), len, out.data(), n);
    return out;
}

std::wstring FormatW(const wchar_t* fmt, ...) {
    wchar_t buf[512];
    va_list ap;
    va_start(ap, fmt);
    const int n = _vsnwprintf(buf, 511, fmt, ap);
    va_end(ap);
    buf[511] = L'\0';
    return n < 0 ? std::wstring(buf) : std::wstring(buf, static_cast<size_t>(n));
}

std::wstring Trim(std::wstring_view s) {
    size_t b = 0, e = s.size();
    while (b < e && std::iswspace(s[b])) ++b;
    while (e > b && std::iswspace(s[e - 1])) --e;
    return std::wstring(s.substr(b, e - b));
}

bool EqualsNoCase(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size()) return false;
    return CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE) ==
           CSTR_EQUAL;
}

std::wstring ExePath() {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (n == 0) return {};
        if (n < path.size()) {
            path.resize(n);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

std::wstring ExeDirectory() {
    std::wstring p = ExePath();
    const size_t slash = p.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring(L".") : p.substr(0, slash);
}
