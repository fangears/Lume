#pragma once
#include "UpdateFeed.h"
#include <windows.h>
#include <memory>

namespace lume::update {

inline constexpr wchar_t applyOption[]=L"--apply-update=";
inline constexpr wchar_t successOption[]=L"--updated=";
inline constexpr wchar_t failureOption[]=L"--update-failed=";

std::wstring ImagePath(HANDLE process=GetCurrentProcess());
bool Installed(const std::wstring& image);
bool PackageIdentity(const std::wstring& file,std::wstring_view version,bool installed);
bool TrustPackage(const std::wstring& current,const std::wstring& file);

class PendingInstall {
public:
    PendingInstall()=default;
    ~PendingInstall();
    PendingInstall(const PendingInstall&)=delete;
    PendingInstall& operator=(const PendingInstall&)=delete;
    void Prepare(const Release&,bool installed,std::string_view data);
    // 在后台完成校验。只有主界面同意退出后，子进程才能改动文件。
    void Start();
    enum class Result { Waiting,Ready,Failed };
    Result Poll() const;
    bool Commit();
private:
    std::wstring dir_;
    HANDLE helper_{},mapping_{};
    void* plan_{};
    bool handedOff_{};
};

int Apply(std::wstring_view arguments);
bool CleanAfterRestart(std::wstring_view token);

} // namespace lume::update
