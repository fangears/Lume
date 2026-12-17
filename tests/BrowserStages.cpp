// 独立桌面实测 Chrome（谷歌浏览器）。不调用用户的配置，不切换输入桌面，不保存窗口画面。
#include "StageFixture.h"
#include "src/StageView.h"

#include <gdiplus.h>
#include <filesystem>

namespace fixture {
namespace fs=std::filesystem;

struct Browser {
    fs::path temp,profile;
    HDESK desk{};
    HANDLE process{};
    DWORD pid{};
    std::vector<HWND> handles;
    void scan() {
        handles.clear();
        EnumDesktopWindows(desk,[](HWND h,LPARAM data)->BOOL {
            auto& self=*reinterpret_cast<Browser*>(data);
            DWORD actual{};
            wchar_t name[128]{};
            if (GetWindowThreadProcessId(h,&actual) && actual==self.pid && IsWindowVisible(h) &&
                !GetWindow(h,GW_OWNER) && (GetWindowLongPtrW(h,GWL_STYLE)&WS_MINIMIZEBOX) &&
                GetClassNameW(h,name,128) && !wcscmp(name,L"Chrome_WidgetWin_1"))
                self.handles.push_back(h);
            return TRUE;
        },reinterpret_cast<LPARAM>(this));
    }
    void start(const fs::path& exe,std::wstring& desktopName) {
        GUID guid{};
        wchar_t id[40]{};
        require(SUCCEEDED(CoCreateGuid(&guid)) && StringFromGUID2(guid,id,40));
        temp=fs::canonical(fs::temp_directory_path());
        auto folder=temp/(L"Lume.Chrome."+std::wstring(id));
        require(fs::create_directory(folder));
        profile=folder;
        for (size_t i=1;i<=6;++i) {
            auto cmd=L"\""+exe.wstring()+L"\" --user-data-dir=\""+profile.wstring()+
                L"\" --no-first-run --no-default-browser-check --disable-background-networking --disable-sync"
                L" --disable-extensions --disable-default-apps --disable-component-update --disable-background-mode"
                L" --new-window about:blank";
            STARTUPINFOW si{sizeof(si)};
            si.lpDesktop=desktopName.data();
            PROCESS_INFORMATION pi{};
            require(CreateProcessW(exe.c_str(),cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,
                                   nullptr,nullptr,&si,&pi)!=FALSE);
            if (!process) {pid=pi.dwProcessId;process=pi.hProcess;}
            else CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
            const auto until=GetTickCount64()+12000;
            do {Sleep(50);scan();} while (handles.size()<i && GetTickCount64()<until);
            require(handles.size()==i);
        }
    }
    void close() {
        if (process) {
            scan();
            for (auto h:handles) PostMessageW(h,WM_CLOSE,0,0);
            const auto status=WaitForSingleObject(process,6000);
            CloseHandle(process);
            process=nullptr;
            require(status==WAIT_OBJECT_0);
        }
        // 仅回收此次成功新建的目录，浏览器未退出或路径变化时保留现场。
        if (profile.empty()) return;
        require(profile.parent_path()==temp && fs::canonical(profile)==profile &&
                !(GetFileAttributesW(profile.c_str())&FILE_ATTRIBUTE_REPARSE_POINT));
        fs::remove_all(profile);
    }
};

void exercise(Browser& s) {
    WindowService service;
    StageManager stage;
    Model model;
    StageView rail;
    DockPalette palette;
    Sleep(400);
    s.scan();
    require(s.handles.size()==6);
    const auto handles=s.handles;
    const auto screen=MonitorFromWindow(handles.front(),MONITOR_DEFAULTTONEAREST);
    model.displays={screen};
    model.stageMode=true;
    MONITORINFO mi{sizeof(mi)};
    require(GetMonitorInfoW(screen,&mi));
    RECT work=mi.rcWork;
    const auto mid=(work.left+work.right)/2;
    RECT desired[2]{{work.left,work.top,mid,work.bottom},{mid,work.top,work.right,work.bottom}};
    auto slot=[&](HWND h)->int{
        auto it=std::ranges::find(handles,h);
        require(it!=handles.end());return int(it-handles.begin());
    };
    for(int i=0;i<4;++i) {
        const auto h=handles[i];
        RECT raw{};
        auto p=snap::Read(h,true);require(p.has_value() && GetWindowRect(h,&raw));
        auto f=p->frame,b=desired[i%2];
        require(SetWindowPos(h,nullptr,b.left+raw.left-f.left,b.top+raw.top-f.top,
            b.right-b.left+raw.right-raw.left-f.right+f.left,b.bottom-b.top+raw.bottom-raw.top-f.bottom+f.top,
            SWP_NOZORDER|SWP_NOACTIVATE|SWP_ASYNCWINDOWPOS)!=0);
    }
    Sleep(400);DwmFlush();
    std::array<RECT,6> original{};
    for(int i=0;i<6;++i) {
        const auto h=handles[i];
        auto p=snap::Read(h,true);require(p.has_value());
        auto f=original[i]=p->frame;
        std::printf("窗口 %d 的初始边界 [%ld,%ld,%ld,%ld]\n",i,f.left,f.top,f.right,f.bottom);
        if(i<4) require(EqualRect(&f,&desired[i%2]));
    }
    auto host=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",L"",WS_POPUP,
                              0,0,180,600,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    require(host!=nullptr);
    stage.SetEnabled(true);
    focus=handles[0];
    int reads=0,late=0,taps=0,maxDelta=0;
    auto sample=[&]{
        pump();
        auto local=service.Snapshot();
        std::erase_if(local,[&](auto& w){return w.processId!=s.pid;});
        require(local.size()==s.handles.size());
        ++reads;
        for (auto& item:local) {
            const auto h=item.handle;
            int i=slot(h);
            item.isActive=h==focus;
            if (i<4){
                auto pane=snap::Read(h,true);
                if (pane) {
                    // 模拟贴靠标记短暂消失后恢复。位置始终取自真实窗口。
                    if (reads==1 || i==2 || i==3) pane->arranged=true;
                    panes[h]=*pane;
                } else panes.erase(h);
            }
        }
        stage.MarkParked(local,desktop);
        model.PreserveFront(local,nullptr);
        model.SetWindows(std::move(local));
    };
    auto entry=[&](int i)->const WindowItem&{
        auto it=std::ranges::find(model.windows,handles[i],&WindowItem::handle);
        require(it!=model.windows.end());return *it;
    };
    sample();
    const auto one=entry(0).snapGroup,two=entry(2).snapGroup;
    require(one && two && one!=two);
    const POINT at{work.left,work.top+6};
    auto verify=[&](int lead,bool stable){
        for(int i=0;i<6;++i){
            const auto& w=entry(i);
            const auto expected=i<2?one:i<4?two:0;
            if (w.snapGroup!=expected)
                std::printf("窗口 %d 分组 %llu，预期 %llu，最小化 %d，调度收起 %d，第 %d 次刷新\n",
                            i,w.snapGroup,expected,int(w.isMinimized),int(w.stageParked),reads);
            require(w.snapGroup==expected);
            if(stable) {
                require(w.stageParked==w.isMinimized);
                if(!w.isMinimized) {
                    auto p=snap::Read(w.handle,true);
                    require(p.has_value());
                    auto a=original[i],b=p->frame;
                    auto delta=std::max({abs(a.left-b.left),abs(a.top-b.top),abs(a.right-b.right),abs(a.bottom-b.bottom)});
                    maxDelta=std::max<int>(maxDelta,delta);
                    require(delta<=8);
                }
            }
        }
        if (!stable) return;
        auto l=model.Rail(true,screen,760);
        require(l.count==(lead<0?4:3));
        rail.Sync(host,l,model,96,{},palette,at,false);
        rail.Place(host,at,0);
        const unsigned expected=lead<0?6:lead<4?4:5;
        if (rail.Count()!=expected) std::printf("预览来源 %u，预期 %u\n",rail.Count(),expected);
        require(rail.Count()==expected);
        for(int i=0;i<6;++i) {
            auto r=rail.Origin(handles[i]);
            if(lead>=0 && SameStageCard(entry(i),entry(lead))){require(IsRectEmpty(&r));continue;}
            require(!IsRectEmpty(&r));
            POINT p{(r.left+r.right)/2-at.x,(r.top+r.bottom)/2-at.y};
            int target=rail.Target(p,model);
            require(target>=0 && model.windows[target].handle==handles[i]);
            ++taps;
        }
    };
    auto settle=[&](int lead) {
        unsigned want=lead<2?3u:lead<4?12u:1u<<lead;
        auto until=GetTickCount64()+2400;
        unsigned showing=0;
        do {
            sample();
            verify(lead,false);
            if(!entry(lead).isMinimized) stage.Focus(model.windows,focus,desktop,foreground);
            showing=0;
            for(int i=0;i<6;++i) if (!entry(i).isMinimized) showing|=1u<<i;
            if(showing==want) break;
            ++late;
            Sleep(2);
        } while(GetTickCount64()<until);
        if (showing!=want) std::printf("目标 %d，可见窗口掩码 %u，预期 %u\n",lead,showing,want);
        require(showing==want);
        DwmFlush();
        sample();verify(lead,true);
    };
    settle(0);
    auto choose=[&](int lead) {
        auto item=entry(lead);
        require(item.isMinimized && item.stageParked);
        auto r=rail.Origin(item.handle);
        POINT point{(r.left+r.right)/2-at.x,(r.top+r.bottom)/2-at.y};
        int choice=rail.Target(point,model);
        require(choice>=0 && model.windows[choice].handle==item.handle);
        stage.Select(model.windows[choice],model.windows,desktop);
        focus=item.handle;
        require(ShowWindowAsync(item.handle,SW_RESTORE));
        stage.RestoreSubmitted(item,desktop);
        settle(lead);
    };
    int switches=0;
    for(int rep=0;rep<8;++rep) {
        for(int lead:{4,2,1,5,3,4,5,0}) {choose(lead);++switches;}
        std::printf("切换 %d 次，采样 %d 次，验证命中 %d 次，过渡状态 %d 次，最大偏差 %d 像素\n",
                    switches,reads,taps,late,maxDelta);
        std::fflush(stdout);
    }
    // 空白桌面接收焦点时，六扇窗口应同时提供四张卡片、六个可点选的预览。
    focus=host;
    require(stage.ParkDesktop(model.windows,screen,desktop,host,foreground));
    const auto parked=GetTickCount64()+2400;
    do {
        sample();
        if (std::ranges::all_of(model.windows,&WindowItem::isMinimized)) break;
        Sleep(2);
    } while (GetTickCount64()<parked);
    require(std::ranges::all_of(model.windows,&WindowItem::isMinimized));
    verify(-1,true);
    choose(0);
    std::printf("显示桌面后四张卡片、六个预览均可定位，恢复第一组后累计命中 %d 次，最大偏差 %d 像素\n",taps,maxDelta);
    // 关闭后台第二组的代表。其余窗口按原身份保留，落单的左窗应可独立点选。
    const auto closed=handles[3],survivor=handles[2];
    require(PostMessageW(closed,WM_CLOSE,0,0)!=FALSE);
    const auto end=GetTickCount64()+3000;
    while (IsWindow(closed) && GetTickCount64()<end) Sleep(10);
    require(!IsWindow(closed));
    s.scan();
    require(s.handles.size()==5);
    sample();
    require(!entry(2).snapGroup && entry(2).stageParked && entry(0).snapGroup==one);
    auto layout=model.Rail(true,screen,760);
    require(layout.count==3);
    rail.Sync(host,layout,model,96,{},palette,at);
    rail.Place(host,at,0);
    auto rect=rail.Origin(survivor);
    const int index=rail.Target({(rect.left+rect.right)/2-at.x,(rect.top+rect.bottom)/2-at.y},model);
    require(index>=0 && model.windows[index].handle==survivor && rail.Count()==3);
    stage.Select(model.windows[index],model.windows,desktop);
    focus=survivor;
    require(ShowWindowAsync(survivor,SW_RESTORE));
    stage.RestoreSubmitted(model.windows[index],desktop);
    const auto restored=GetTickCount64()+2400;
    do {
        sample();
        stage.Focus(model.windows,focus,desktop,foreground);
        if (!entry(2).isMinimized && std::ranges::count(model.windows,true,&WindowItem::isMinimized)==4) break;
        Sleep(2);
    } while (GetTickCount64()<restored);
    std::printf("关闭后分组 %llu %llu %llu，已最小化 %td，侧栏 %td\n",
                entry(0).snapGroup,entry(1).snapGroup,entry(2).snapGroup,
                std::ranges::count(model.windows,true,&WindowItem::isMinimized),
                std::ranges::count(model.windows,true,&WindowItem::stageParked));
    require(!entry(2).isMinimized && !entry(2).snapGroup && entry(0).snapGroup==one &&
            entry(1).snapGroup==one && std::ranges::count(model.windows,true,&WindowItem::isMinimized)==4 &&
            std::ranges::count(model.windows,true,&WindowItem::stageParked)==4);
    rail.Clear();
    DestroyWindow(host);
    stage.SetEnabled(false);
    panes.clear();
}
} // namespace fixture

int wmain(int argc,wchar_t** argv) {
    if (argc!=2) return 2;
    const auto exe=std::filesystem::absolute(argv[1]);
    if (!std::filesystem::is_regular_file(exe) || _wcsicmp(exe.filename().c_str(),L"chrome.exe")) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    auto name=L"Lume.Test.Browser."+std::to_wstring(GetCurrentProcessId());
    const auto old=GetThreadDesktop(GetCurrentThreadId());
    const auto desk=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
    if (!desk || !SetThreadDesktop(desk)) return 77;
    if (FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED))) return 3;
    Gdiplus::GdiplusStartupInput config;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token,&config,nullptr)!=Gdiplus::Ok) return 4;
    int result{};
    fixture::Browser browser;
    browser.desk=desk;
    try {
        browser.start(exe,name);
        fixture::exercise(browser);
    } catch (const std::exception& e) {std::fprintf(stderr,"%s\n",e.what());result=1;}
    try {browser.close();}
    catch (const std::exception& e) {
        std::fprintf(stderr,"%s\n",e.what());
        std::fwprintf(stderr,L"保留临时配置 %ls\n",browser.profile.c_str());
        result=1;
    }
    Gdiplus::GdiplusShutdown(token);
    CoUninitialize();
    SetThreadDesktop(old);
    CloseDesktop(desk);
    if (!result) std::puts("六扇浏览器窗口的分屏切换、点击、位置及关闭后单列检查通过。");
    return result;
}
