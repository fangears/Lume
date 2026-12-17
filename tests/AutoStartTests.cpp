#include "Services/AutoStart.h"
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <source_location>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using lume::AutoStart;
constexpr wchar_t run[]=L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t name[]=L"fangears.Lume";

void require(bool ok,std::source_location at=std::source_location::current()) {
    if (!ok) throw std::runtime_error("登录启动项测试失败，第 "+std::to_string(at.line())+" 行");
}

// 仅在本测试进程把当前用户根键指向新建的临时项。重定向未成功时绝不调用设置接口。
struct Profile {
    std::wstring path=L"Software\\Lume.Test.AutoStart."+std::to_wstring(GetCurrentProcessId())+
                      L"."+std::to_wstring(GetTickCount64());
    HKEY root{},key{};
    bool created{},mapped{};
    void open() {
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

void check() {
    Profile profile;
    profile.open();
    HKEY& key=profile.key;
    require(AutoStart::Enabled()==false && AutoStart::Set(false));
    require(RegOpenKeyExW(profile.root,run,0,KEY_QUERY_VALUE,&key)==ERROR_FILE_NOT_FOUND);
    require(AutoStart::Set(true) && AutoStart::Set(true) && AutoStart::Enabled()==true);
    require(RegOpenKeyExW(profile.root,run,0,KEY_QUERY_VALUE|KEY_SET_VALUE,&key)==ERROR_SUCCESS);
    wchar_t file[261]{};
    const auto size=GetModuleFileNameW(nullptr,file,261);
    require(size && size<=260);
    const auto command=L"\""+std::wstring(file,size)+L"\" --quiet";
    auto matches=[&](DWORD expected,const std::wstring& value) {
        std::vector<wchar_t> buffer(value.size()+1);
        DWORD type{},bytes=static_cast<DWORD>(buffer.size()*sizeof(wchar_t));
        return RegQueryValueExW(key,name,nullptr,&type,reinterpret_cast<BYTE*>(buffer.data()),&bytes)==ERROR_SUCCESS &&
            type==expected && bytes==value.size()*sizeof(wchar_t) && !std::memcmp(buffer.data(),value.data(),bytes);
    };
    require(matches(REG_SZ,command+L'\0'));
    DWORD unrelated=42;
    require(RegSetValueExW(key,L"Other",0,REG_DWORD,reinterpret_cast<BYTE*>(&unrelated),sizeof(unrelated))==ERROR_SUCCESS);
    require(AutoStart::Set(false) && AutoStart::Set(false) && AutoStart::Enabled()==false);
    require(RegQueryValueExW(key,name,nullptr,nullptr,nullptr,nullptr)==ERROR_FILE_NOT_FOUND);
    auto conflict=[&](DWORD type,const std::wstring& data,std::source_location at=std::source_location::current()) {
        // 末尾放非空哨兵，以免系统补上长度之外恰好存在的字符串终止符。
        const auto buffer=data+L'x';
        require(RegSetValueExW(key,name,0,type,reinterpret_cast<const BYTE*>(buffer.data()),
                               static_cast<DWORD>(data.size()*sizeof(wchar_t)))==ERROR_SUCCESS);
        require(matches(type,data),at);
        require(!AutoStart::Enabled().has_value(),at);
        require(!AutoStart::Set(true) && !AutoStart::Set(false) && matches(type,data),at);
    };
    conflict(REG_SZ,std::wstring(L"\"C:\\其他位置\\Lume.exe\" --quiet")+L'\0');
    conflict(REG_SZ,command+L" --settings"+L'\0');
    conflict(REG_EXPAND_SZ,command+L'\0');
    conflict(REG_BINARY,command+L'\0');
    conflict(REG_SZ,command);
    conflict(REG_SZ,command+L'\0'+L"x");
    conflict(REG_SZ,std::wstring(1024,L'x')+L'\0');
    DWORD actual{},bytes=sizeof(actual);
    require(RegGetValueW(key,nullptr,L"Other",RRF_RT_REG_DWORD,nullptr,&actual,&bytes)==ERROR_SUCCESS && actual==42);
}
} // namespace

int main() {
    try {check();}
    catch (const std::exception& e) {std::fprintf(stderr,"%s\n",e.what());return 1;}
    std::puts("已在隔离注册表验证默认关闭、开启与关闭、命令格式、同名冲突及其他启动项保护。");
}
