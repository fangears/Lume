#include "AutoStart.h"

#include <windows.h>
#include <cstring>
#include <cwchar>
#include <string>

namespace lume {
namespace {
constexpr wchar_t runKey[]=L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t valueName[]=L"fangears.Lume";
constexpr DWORD commandLimit=260; // 系统登录启动项限制整条命令的长度，包括引号和参数。

struct Key {
    HKEY handle{};
    ~Key() {if (handle) RegCloseKey(handle);}
};

std::wstring Command() {
    wchar_t path[commandLimit+1];
    const auto size=GetModuleFileNameW(nullptr,path,commandLimit+1);
    if (!size || size>commandLimit) return {};
    auto command=L"\""+std::wstring(path,size)+L"\" --quiet";
    if (command.size()>commandLimit) return {};
    return command;
}

std::optional<bool> Read(HKEY key,const std::wstring& command) {
    wchar_t text[commandLimit+1];
    DWORD type{},size=sizeof(text);
    const auto result=RegQueryValueExW(key,valueName,nullptr,&type,reinterpret_cast<BYTE*>(text),&size);
    if (result==ERROR_FILE_NOT_FOUND) return false;
    // 同名值可能属于另一份便携版，也可能夹带额外参数。核对原始类型、长度与终止符。
    // 路径部分按 Windows 文件系统规则忽略大小写，命令参数（" --quiet"）仍严格区分大小写。
    constexpr size_t suffixLen=8; // " --quiet"
    if (result!=ERROR_SUCCESS || type!=REG_SZ || size!=(command.size()+1)*sizeof(wchar_t) ||
        text[command.size()]!=L'\0' || command.size()<=suffixLen) return {};
    const auto pathLen=static_cast<int>(command.size()-suffixLen);
    if (CompareStringOrdinal(text,pathLen,command.c_str(),pathLen,TRUE)!=CSTR_EQUAL) return {};
    if (std::wmemcmp(text+pathLen,command.c_str()+pathLen,suffixLen)!=0) return {};
    return true;
}
} // namespace

std::optional<bool> AutoStart::Enabled() {
    const auto command=Command();
    if (command.empty()) return {};
    Key key;
    const auto result=RegOpenKeyExW(HKEY_CURRENT_USER,runKey,0,KEY_QUERY_VALUE,&key.handle);
    if (result==ERROR_FILE_NOT_FOUND || result==ERROR_PATH_NOT_FOUND) return false;
    if (result!=ERROR_SUCCESS) return {};
    return Read(key.handle,command);
}

bool AutoStart::Set(bool enable) {
    const auto command=Command();
    if (command.empty()) return false;
    Key key;
    constexpr REGSAM access=KEY_QUERY_VALUE|KEY_SET_VALUE;
    const auto result=enable
        ? RegCreateKeyExW(HKEY_CURRENT_USER,runKey,0,nullptr,0,access,nullptr,&key.handle,nullptr)
        : RegOpenKeyExW(HKEY_CURRENT_USER,runKey,0,access,&key.handle);
    if (!enable && (result==ERROR_FILE_NOT_FOUND || result==ERROR_PATH_NOT_FOUND)) return true;
    if (result!=ERROR_SUCCESS) return false;
    const auto current=Read(key.handle,command);
    if (!current) return false;
    if (*current==enable) return true;
    const auto changed=enable
        ? RegSetValueExW(key.handle,valueName,0,REG_SZ,reinterpret_cast<const BYTE*>(command.c_str()),
                         static_cast<DWORD>((command.size()+1)*sizeof(wchar_t)))
        : RegDeleteValueW(key.handle,valueName);
    return changed==ERROR_SUCCESS && Read(key.handle,command)==enable;
}

} // namespace lume
