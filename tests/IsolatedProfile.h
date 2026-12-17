#pragma once
#include <windows.h>
#include <stdexcept>
#include <string>

namespace lume::test {
// 仅在本测试进程把当前用户根键指向新建的临时项。重定向未成功时绝不调用设置接口。
struct Profile {
    std::wstring path=L"Software\\Lume.Test.AutoStart."+std::to_wstring(GetCurrentProcessId())+
                      L"."+std::to_wstring(GetTickCount64());
    HKEY root{},key{};
    bool created{},mapped{};
    Profile()=default;
    Profile(const Profile&)=delete;
    Profile& operator=(const Profile&)=delete;
    void open() {
        const auto require=[](bool ok) {
            if (!ok) throw std::runtime_error("无法隔离登录启动项测试，已停止操作。");
        };
        DWORD disposition{};
        require(RegCreateKeyExW(HKEY_CURRENT_USER,path.c_str(),0,nullptr,0,KEY_ALL_ACCESS,nullptr,
                                &root,&disposition)==ERROR_SUCCESS);
        created=disposition==REG_CREATED_NEW_KEY;
        require(created);
        mapped=RegOverridePredefKey(HKEY_CURRENT_USER,root)==ERROR_SUCCESS;
        require(mapped);
        // 通过不受重定向影响的原始句柄交叉验证隔离范围。
        DWORD marker=GetCurrentProcessId(),actual{},bytes=sizeof(actual);
        require(RegSetValueExW(root,L"Test",0,REG_DWORD,reinterpret_cast<BYTE*>(&marker),sizeof(marker))==ERROR_SUCCESS);
        require(RegGetValueW(HKEY_CURRENT_USER,nullptr,L"Test",RRF_RT_REG_DWORD,nullptr,&actual,&bytes)==ERROR_SUCCESS &&
                marker==actual);
    }
    ~Profile() {
        if (key) RegCloseKey(key);
        if (mapped) RegOverridePredefKey(HKEY_CURRENT_USER,nullptr);
        if (root) RegCloseKey(root);
        if (created) RegDeleteTreeW(HKEY_CURRENT_USER,path.c_str());
    }
};
} // namespace lume::test
