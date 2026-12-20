#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <string>
#include <string_view>

// Minimal COM smart pointer. MinGW ships WRL only partially, so we carry our own.
template <class T>
class ComPtr {
public:
    ComPtr() = default;
    ComPtr(const ComPtr& o) : p_(o.p_) { if (p_) p_->AddRef(); }
    ComPtr(ComPtr&& o) noexcept : p_(o.p_) { o.p_ = nullptr; }
    ~ComPtr() { Reset(); }

    ComPtr& operator=(const ComPtr& o) {
        if (this != &o) { Reset(); p_ = o.p_; if (p_) p_->AddRef(); }
        return *this;
    }
    ComPtr& operator=(ComPtr&& o) noexcept {
        if (this != &o) { Reset(); p_ = o.p_; o.p_ = nullptr; }
        return *this;
    }

    void Reset() {
        if (p_) { T* p = p_; p_ = nullptr; p->Release(); }
    }
    T* Get() const { return p_; }
    T** Put() { Reset(); return &p_; }
    T* operator->() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }

private:
    T* p_ = nullptr;
};

// FNV-1a, used to skip redraws when nothing visible changed.
constexpr uint64_t kHashSeed = 1469598103934665603ull;

inline uint64_t HashBytes(uint64_t h, const void* data, size_t n) {
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

template <class T>
inline uint64_t HashValue(uint64_t h, const T& v) {
    return HashBytes(h, &v, sizeof(T));
}

inline uint64_t HashString(uint64_t h, std::wstring_view s) {
    h = HashValue(h, s.size());
    return HashBytes(h, s.data(), s.size() * sizeof(wchar_t));
}

std::wstring ToWide(std::string_view s, UINT codepage);
std::wstring FormatW(const wchar_t* fmt, ...);
std::wstring Trim(std::wstring_view s);
bool EqualsNoCase(std::wstring_view a, std::wstring_view b);
std::wstring ExePath();
std::wstring ExeDirectory();

// GetProcAddress returns FARPROC; route through void* to keep -Wcast-function-type quiet.
template <class Fn>
inline Fn LoadProc(const wchar_t* module, const char* name) {
    HMODULE m = GetModuleHandleW(module);
    return m ? reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(m, name))) : nullptr;
}
