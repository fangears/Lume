#include "Services/AutoStart.h"
#include "Services/StartupSettings.h"
#include "IsolatedProfile.h"
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <source_location>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
using lume::AutoStart;
using lume::test::Profile;
constexpr wchar_t run[]=L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t name[]=L"fangears.Lume";

void require(bool ok,std::source_location at=std::source_location::current()) {
    if (!ok) throw std::runtime_error("登录启动项测试失败，第 "+std::to_string(at.line())+" 行");
}

void check() {
    Profile profile;
    profile.open();
    HKEY& key=profile.key;
    require(AutoStart::Enabled()==false && AutoStart::Set(false));
    require(RegOpenKeyExW(profile.root,run,0,KEY_QUERY_VALUE,&key)==ERROR_FILE_NOT_FOUND);
    // 文件和登录项同时隔离。仅在创建新配置时写入一次，不能重置用户关闭的功能。
    using namespace lume;
    namespace fs=std::filesystem;
    const auto dir=fs::temp_directory_path()/(L"Lume.Startup."+std::to_wstring(GetCurrentProcessId())+
                                             L"."+std::to_wstring(GetTickCount64()));
    require(fs::create_directory(dir));
    const auto path=(dir/L"desktop.layout").wstring();
    Model fresh;
    require(LoadStartupSettings(fresh,path,true)==StartupSettings::Loaded && !fs::exists(path));
    require(AutoStart::Enabled()==false);
    require(LoadStartupSettings(fresh,path)==StartupSettings::Created && AutoStart::Enabled()==true);
    require(!fresh.showZones && fresh.autoZones && !fresh.stageMode && fresh.showMenuBar && fresh.showDock && fresh.hideTaskbar);
    require(AutoStart::Set(false));
    Model again;
    require(LoadStartupSettings(again,path)==StartupSettings::Loaded && AutoStart::Enabled()==false);
    again.showZones=again.autoZones=again.stageMode=again.showMenuBar=again.showDock=false;
    require(again.Save(path));
    Model disabled;
    require(LoadStartupSettings(disabled,path)==StartupSettings::Loaded && AutoStart::Enabled()==false);
    require(!disabled.showZones && !disabled.autoZones && !disabled.stageMode &&
            !disabled.showMenuBar && !disabled.showDock);
    Model session;
    session.showZones=session.stageMode=true;
    const Model::Switch keys[]{&Model::showZones,&Model::stageMode,&Model::hideTaskbar,&Model::showDock,&Model::showMenuBar};
    for (auto flag:keys) {
        session.Suspend(flag);
        session.Suspend(flag);
        require(!(session.*flag) && session.Preferred(flag));
    }
    session.dockZoom=150;
    require(session.Save(path) && again.Load(path) && again.dockZoom==150);
    for (auto flag:keys) {
        require(again.*flag && !(session.*flag));
        require(session.SetPreference(flag,false));
    }
    require(session.Save(path) && again.Load(path));
    for (auto flag:keys) require(!(again.*flag));

    // 模拟更新后旧进程仍持有文件，先短暂占用，再持续至全部重试结束。
    auto lock=[&] {
        HANDLE file=CreateFileW(path.c_str(),GENERIC_READ,0,nullptr,OPEN_EXISTING,0,nullptr);
        require(file!=INVALID_HANDLE_VALUE);
        return file;
    };
    std::jthread release([file=lock()] {Sleep(50);CloseHandle(file);});
    require(LoadStartupSettings(again,path)==StartupSettings::Loaded && again.dockZoom==150);
    release.join();
    const auto fileLock=lock();
    Model locked;
    require(LoadStartupSettings(locked,path)==StartupSettings::ReadFailed);
    require(CloseHandle(fileLock) && !locked.Save(path) && again.Load(path) && again.dockZoom==150);

    require((std::ofstream(path)<<"broken").good());
    require(LoadStartupSettings(disabled,path)==StartupSettings::ReadFailed && fs::file_size(path)==6 &&
            AutoStart::Enabled()==false);
    disabled.showZones=true;
    require(!disabled.Save(path) && fs::file_size(path)==6);
    disabled.ResetDefaults();
    require(disabled.Save(path) && again.Load(path) && !again.showZones);
    const std::string future="On\tFutureSwitch\r\nOff\tFutureOff\r\nFutureKey\tone\ttwo\r\n";
    require((std::ofstream(path,std::ios::binary|std::ios::app)<<future).good());
    auto retained=[&] {
        std::ifstream stream(path,std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(stream),{}).ends_with(future);
    };
    require(again.Load(path) && again.Save(path) && retained());
    again.ResetDefaults();
    require(again.Save(path) && retained());
    again.ResetDefaults(ResetMode::Full);
    require(again.Save(path) && !retained());
    require(fs::remove(path) && fs::remove(dir));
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
    // 仅路径大小写不同仍属于本程序；参数大小写不同则视为外部项。
    {
        auto swapped=command;
        const size_t suffixPos=swapped.size()-8;
        for (size_t i=0;i<suffixPos;++i) {
            if (swapped[i]>=L'A' && swapped[i]<=L'Z') swapped[i]=static_cast<wchar_t>(swapped[i]-L'A'+L'a');
            else if (swapped[i]>=L'a' && swapped[i]<=L'z') swapped[i]=static_cast<wchar_t>(swapped[i]-L'a'+L'A');
        }
        const auto data=swapped+L'\0';
        require(RegSetValueExW(key,name,0,REG_SZ,reinterpret_cast<const BYTE*>(data.data()),
                               static_cast<DWORD>(data.size()*sizeof(wchar_t)))==ERROR_SUCCESS);
        require(AutoStart::Enabled()==true);
        require(AutoStart::Set(false) && AutoStart::Enabled()==false);
    }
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
    auto wrongCaseFlag=command;
    wrongCaseFlag[wrongCaseFlag.size()-5]=L'Q';
    conflict(REG_SZ,wrongCaseFlag+L'\0');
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
    std::puts("已在隔离注册表验证首次默认开启、重启保留偏好、命令格式、同名冲突及其他启动项保护。");
}
