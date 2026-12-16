#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace lume::update {

inline constexpr wchar_t repo[]=L"https://github.com/fangears/Lume/releases";
inline constexpr unsigned packageLimit=32u*1024*1024;
using Version=std::array<unsigned short,3>;
struct Failure { const wchar_t* message; };
std::optional<Version> ParseVersion(std::wstring_view text);
std::wstring Notes(std::wstring_view version);
std::wstring Digest(std::string_view bytes);

struct Asset {
    std::wstring name,sha;
    unsigned size{};
    bool Matches(std::string_view bytes) const;
};
struct Release {
    std::wstring version;
    bool newer{};
    Asset program,checksums;
};
struct Transfer {
    std::atomic<bool> canceled{};
    std::atomic<int> progress{};
    void (*notify)(void*){};
    void* context{};
    void Progress(int value);
};

std::optional<Release> ParseRelease(std::string_view json,std::wstring_view current,bool installed);
bool ConfirmChecksum(std::string_view body,const Asset& program);
bool RedirectAllowed(std::wstring_view location);
Release Check(Transfer& transfer,std::wstring_view current,bool installed);
std::string Download(Transfer& transfer,const Release& release);

} // namespace lume::update
