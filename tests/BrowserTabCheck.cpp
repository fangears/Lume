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
std::atomic<HWND> testForeground{};
HWND WINAPI TestForeground() {return testForeground.load();}
}
#define GetForegroundWindow TestForeground
#include "Services/BrowserTabs.cpp"
#undef GetForegroundWindow
#include "src/DockPreview.h"

namespace fixture {
void exercise(Browser& s,bool incognito,const fs::path& exe) {
    using namespace lume;
    using namespace lume::tabs;
    s.scan();require(s.handles.size()==1);
    WindowItem w;
    w.exePath=exe.wstring();
    require(Supported(w));
    w.handle=s.handles.front();
    w.threadId=GetWindowThreadProcessId(w.handle,&w.processId);
    testForeground=w.handle;
    const auto window=w.Identity();
    auto host=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",L"",WS_POPUP,
        0,700,900,60,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    require(host!=nullptr);
    ShowWindow(host,SW_SHOWNOACTIVATE);
    FontCache fonts;
    DockPreview panel;
    constexpr UINT message=WM_APP+101;
    Service tabs;
    auto watch=[&]{tabs.Watch(host,message,{&w,1});};
    watch();
    UINT_PTR serial=0;
    auto inspect=[&](bool loading=false) {
        const auto start=GetTickCount64();
        auto retry=start+1200;
        tabs.Inspect(window,++serial);
        List list;
        MSG msg{};
        while (GetTickCount64()-start<5200) {
            if (PeekMessageW(&msg,host,message,message,PM_REMOVE) && tabs.Take(msg.wParam,list)) {
                if (!loading || (list.items.size()==3 && list.items[0].title==L"TestTab-0" &&
                    list.items[1].title==L"TestTab-1" && list.items[2].title==L"TestTab-0")) break;
                Sleep(80);
                tabs.Inspect(window,++serial);
                retry=GetTickCount64()+1200;
            } else if (loading && list.items.empty() && GetTickCount64()>=retry) {
                tabs.Inspect(window,++serial);
                retry=GetTickCount64()+1200;
            }
            Sleep(5);
        }
        std::printf("result %zu @ %llu ms, ",list.items.size(),GetTickCount64()-start);
        for (const auto& tab:list.items) std::printf("%s%s ",tab.selected?"selected":"other",tab.image?"+image":"");
        std::puts("");
        require(list.window==window && list.items.size()==3);
        return list;
    };
    auto click=[&](const List& list,int index) {
        Model model;
        model.SetWindows({w});
        require(panel.Show(host,model,0,{490,700},{0,0,1024,768},96,false,fonts));
        const auto token=panel.Token();
        RECT original{};
        require(GetWindowRect(panel.Window(),&original));
        panel.SetTabs(token,list);
        RECT area{};
        require(GetWindowRect(panel.Window(),&area) && EqualRect(&area,&original) && panel.Count()==1);
        const auto tap=[&](int x,int y) {
            const auto pt=MAKELPARAM(x,y);
            SendMessageW(panel.Window(),WM_MOUSEMOVE,0,pt);
            SendMessageW(panel.Window(),WM_LBUTTONDOWN,MK_LBUTTON,pt);
            SendMessageW(panel.Window(),WM_LBUTTONUP,0,pt);
        };
        tap(area.right-area.left-50,22);
        require(GetClientRect(panel.Window(),&area) && area.right>=500 && panel.Count()==1);
        tap(area.right-112,56+34*index);
        MSG msg{};
        require(PeekMessageW(&msg,host,previewPicked,previewPicked,PM_REMOVE) && msg.wParam==token);
        WindowIdentity picked;
        Key key;
        require(panel.Pick(token,picked,key) && picked==window && key==list.items[index].key);
        require(tabs.Select(picked,std::move(key)));
    };
    auto list=inspect(true);
    require(list.items[0].selected && list.items[0].title==L"TestTab-0" && !list.items[1].image);
    Sleep(400);
    tabs.Observe(window);
    Sleep(550);
    list=inspect();
    require(!!list.items[0].image==!incognito && !list.items[1].image && !list.items[2].image);
    const auto labels=ReadLabels(window);
    if (incognito) require(labels.items.empty());
    else {
        require(labels.window==window && labels.items.size()==list.items.size());
        for (size_t i=0;i<labels.items.size();++i) {
            const auto& item=labels.items[i];
            require(item.key==list.items[i].key && item.title==list.items[i].title &&
                    item.selected==list.items[i].selected && !item.image);
        }
    }
    std::printf("agent labels %zu\n",labels.items.size());
    require(list.items[0].title==list.items[2].title && list.items[0].key!=list.items[2].key);
    const auto switched=GetTickCount64();
    click(list,1);
    wchar_t title[512]{};
    do {
        Sleep(5);
        GetWindowTextW(w.handle,title,512);
    } while (!wcsstr(title,L"TestTab-1") && GetTickCount64()-switched<4000);
    require(wcsstr(title,L"TestTab-1"));
    std::printf("click to title %llu ms\n",GetTickCount64()-switched);
    list=inspect();
    require(list.items[1].selected);
    if (!incognito) {
        const auto selected=ReadLabels(window);
        require(selected.items.size()==3 && selected.items[1].selected && selected.items[1].key==labels.items[1].key);
    }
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
    click(list,2);
    ShowWindowAsync(w.handle,SW_RESTORE);
    Sleep(700);
    list=inspect();
    require(list.items[2].selected && !list.items[2].image);
    tabs.Observe(window);
    Sleep(600);
    list=inspect();
    require(list.items[2].selected && !!list.items[2].image==!incognito);
    if (!incognito) {
        require(list.items[0].image && center(*list.items[0].image)==0x00cc55);
        require(center(*list.items[2].image)==0x1111ff);
    }
    click(list,0);
    Sleep(400);
    list=inspect();
    require(list.items[0].selected && !list.items[2].selected);
    // 模拟点击后窗口尚未回到前台，此时切走桌面又立刻返回。旧选择不能补发。
    testForeground=nullptr;
    tabs.Select(window,list.items[2].key);
    Sleep(40);
    tabs.Watch(host,message,{});
    watch();
    testForeground=w.handle;
    list=inspect();
    require(list.items[0].selected && !list.items[2].selected);
    require(std::ranges::none_of(list.items,[](const Tab& t){return t.image!=nullptr;}));
    tabs.Stop();
    testForeground=nullptr;
    DestroyWindow(host);
}
} // namespace fixture
int wmain(int argc,wchar_t** argv) {
    if (argc!=2 && argc!=3) return 2;
    const bool incognito=argc==3 && !wcscmp(argv[2],L"--incognito");
    const auto exe=std::filesystem::absolute(argv[1]);
    if (!std::filesystem::is_regular_file(exe) || (_wcsicmp(exe.filename().c_str(),L"chrome.exe") &&
        _wcsicmp(exe.filename().c_str(),L"msedge.exe"))) return 2;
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
        fixture::exercise(browser,incognito,exe);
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
