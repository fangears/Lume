#include <windows.h>
#include <objbase.h>
#include <uiautomation.h>
#include <wrl/client.h>
#include <filesystem>
#include <fstream>
#include <cstdio>
#include <stdexcept>
#include <vector>
#include <string>
#include <clocale>
#include <source_location>
#include <atomic>

namespace fixture {
void require(bool v,std::source_location l=std::source_location::current()) {
    if (!v) throw std::runtime_error("浏览器标签验证失败，第 "+std::to_string(l.line())+" 行");
}
}
#include "BrowserFixture.h"

// 前台仅对隔离桌面内这一扇临时浏览器模拟，真实输入桌面不会转入测试窗口。
namespace {
std::atomic<HWND> focused{};
HWND WINAPI TestForeground() {return focused.load();}
}
#define GetForegroundWindow TestForeground
#include "Services/BrowserTabs.cpp"
#undef GetForegroundWindow

namespace fixture {
void exercise(Browser& s,bool incognito) {
    using namespace lume;
    using namespace lume::tabs;
    Sleep(820);
    s.scan();require(s.handles.size()==1);
    WindowItem w;
    w.exePath=L"chrome.exe";
    w.handle=s.handles.front();
    w.threadId=GetWindowThreadProcessId(w.handle,&w.processId);
    focused=w.handle;
    const auto window=w.Identity();
    auto host=CreateWindowExW(0,L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,GetModuleHandleW(nullptr),nullptr);
    require(host!=nullptr);
    constexpr UINT message=WM_APP+101;
    Service tabs;
    auto watch=[&]{tabs.Watch(host,message,{&w,1});};
    watch();
    UINT_PTR serial=0;
    auto inspect=[&] {
        const auto start=GetTickCount64();
        tabs.Inspect(window,++serial);
        List list;
        MSG msg{};
        while (GetTickCount64()-start<5200) {
            if (PeekMessageW(&msg,host,message,message,PM_REMOVE) && tabs.Take(msg.wParam,list)) break;
            Sleep(5);
        }
        std::printf("result %zu @ %llu ms, ",list.items.size(),GetTickCount64()-start);
        for (const auto& tab:list.items) std::printf("%s%s ",tab.selected?"selected":"other",tab.image?"+image":"");
        std::puts("");
        require(list.window==window && list.items.size()==3);
        return list;
    };
    auto list=inspect();
    require(list.items[0].selected && list.items[0].title==L"TestTab-0" && !list.items[1].image);
    tabs.Observe(window);
    Sleep(550);
    list=inspect();
    require(!!list.items[0].image==!incognito && !list.items[1].image && !list.items[2].image);
    require(list.items[0].title==list.items[2].title && list.items[0].key!=list.items[2].key);
    tabs.Select(window,list.items[1].key);
    Sleep(250);
    list=inspect();
    require(list.items[1].selected);
    Sleep(400);
    tabs.Observe(window);
    Sleep(700);
    list=inspect();
    require(list.items[1].selected && !!list.items[0].image==!incognito && !!list.items[1].image==!incognito &&
            !list.items[2].image);
    const auto center=[](const Image& img){return img.pixels[(img.height/2)*img.width+img.width/2]&0xffffff;};
    if (!incognito) {
        std::printf("colors %x %x\n",center(*list.items[0].image),center(*list.items[1].image));
        require(center(*list.items[0].image)==0x00cc55 && center(*list.items[1].image)==0xbb0033);
    }
    ShowWindowAsync(w.handle,SW_SHOWMINNOACTIVE);Sleep(500);
    require(IsIconic(w.handle));
    list=inspect();
    require(!!list.items[0].image==!incognito && !!list.items[1].image==!incognito && !list.items[2].image);
    tabs.Select(window,list.items[2].key);
    ShowWindowAsync(w.handle,SW_RESTORE);
    Sleep(700);
    list=inspect();
    require(list.items[2].selected && !list.items[2].image);
    tabs.Watch(host,message,{});
    watch();
    list=inspect();
    require(std::ranges::none_of(list.items,[](const Tab& t){return t.image!=nullptr;}));
    tabs.Stop();
    focused=nullptr;
    DestroyWindow(host);
}
} // namespace fixture
int wmain(int argc,wchar_t** argv) {
    if (argc!=2 && argc!=3) return 2;
    const bool incognito=argc==3 && !wcscmp(argv[2],L"--incognito");
    const auto exe=std::filesystem::absolute(argv[1]);
    if (!std::filesystem::is_regular_file(exe) || _wcsicmp(exe.filename().c_str(),L"chrome.exe")) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    auto name=L"Lume.Test.Tabs."+std::to_wstring(GetCurrentProcessId());
    const auto old=GetThreadDesktop(GetCurrentThreadId());
    const auto desk=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
    if (!desk || !SetThreadDesktop(desk)) return 77;
    if (FAILED(CoInitializeEx(nullptr,COINIT_MULTITHREADED))) return 3;
    int result{};
    fixture::Browser browser;
    browser.desk=desk;
    try {
        browser.start(exe,name,true,incognito);
        fixture::exercise(browser,incognito);
    } catch (const std::exception& e) {std::fprintf(stderr,"%s\n",e.what());result=1;}
    try {browser.close();}
    catch (const std::exception& e) {
        std::fprintf(stderr,"%s\n",e.what());
        std::fwprintf(stderr,L"保留临时配置 %ls\n",browser.profile.c_str());
        result=1;
    }

    CoUninitialize();
    SetThreadDesktop(old);
    CloseDesktop(desk);

    return result;
}
