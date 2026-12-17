// 只在未切到输入端的独立桌面上显示预览。所有测试窗口都由本线程创建。
#include "src/MissionControl.h"
#include "src/DockGlass.h"
#include "Services/Dpi.h"
#include <objidl.h>
#include <gdiplus.h>
#include <imm.h>
#include <algorithm>
#include <cstdio>
#include <source_location>
#include <stdexcept>

namespace {
using namespace lume;
using namespace std::chrono_literals;
void check(bool ok,std::source_location at=std::source_location::current()) {
    if (!ok) throw std::runtime_error("调度中心交互测试失败，第 "+std::to_string(at.line())+" 行");
}
HWND host(HMONITOR monitor) {
    for (HWND h{};(h=FindWindowExW(nullptr,h,L"Lume.Mission",nullptr));)
        if (MonitorFromWindow(h,MONITOR_DEFAULTTONULL)==monitor) return h;
    return nullptr;
}
void click(HWND h,POINT p) {
    const auto xy=MAKELPARAM(p.x,p.y);
    SendMessageW(h,WM_MOUSEMOVE,0,xy);
    SendMessageW(h,WM_LBUTTONDOWN,MK_LBUTTON,xy);
    SendMessageW(h,WM_LBUTTONUP,0,xy);
}
void paint() {
    constexpr int w=1198,h=723;
    FontCache fonts;
    auto dc=CreateCompatibleDC(nullptr);
    BITMAPINFO fmt{};
    fmt.bmiHeader={sizeof(BITMAPINFOHEADER),w,-h,1,32,BI_RGB};
    void* data{};
    auto bitmap=CreateDIBSection(dc,&fmt,DIB_RGB_COLORS,&data,nullptr,0);
    check(bitmap && dc && data);
    auto prev=SelectObject(dc,bitmap);
    auto pixels=static_cast<DWORD*>(data);
    MissionView view;
    const std::array<SIZE,4> sizes{{{1260,840},{1024,630},{1820,1054},{420,864}}};
    std::vector<WindowItem> items(4);
    for (int i=0;i<4;++i) {
        items[i].title=L"调度中心预览  "+std::to_wstring(i);
        view.cards.push_back({&items[i],i%2==0});
    }
    for (int dpi:{96,120,144,192}) {
        view.layout=MissionLayout::Arrange(w,h,dpi,sizes);
        view.hasCurrent=true;
        view.selected=2;
        view.Backdrop({0,0,w,h},nullptr,true);
        view.Paint(dc,fonts,{0,0,w,h});
        GdiFlush();
        const std::vector<DWORD> full(pixels,pixels+w*h);
        const auto& s=view.layout.slots[2];
        for (RECT r: {RECT{s.image.x-7,s.image.y-7,s.image.right()+7,s.label.bottom()+7}, RECT{w-170,1,w,115}}) {
            for (auto y=r.top;y<r.bottom;++y) std::fill(pixels+y*w+r.left,pixels+y*w+r.right,0u);
            view.Paint(dc,fonts,r);
            GdiFlush();
            int different=0;
            for (int i=0;i<w*h;++i) if ((pixels[i]&0xffffff)!=(full[i]&0xffffff)) ++different;
            if (different) std::fprintf(stderr,"cropped repaint at %d DPI differs by %d pixels\n",dpi,different);
            check(!different);
        }
    }
    SelectObject(dc,prev);
    DeleteObject(bitmap);
    DeleteDC(dc);
}
void test() {
    Model m;
    m.showDock=m.stageMode=false;
    const auto primary=MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY);
    m.displays.push_back(primary);
    EnumDisplayMonitors(nullptr,nullptr,[](HMONITOR mon,HDC,LPRECT,LPARAM p)->BOOL {
        auto& list=*reinterpret_cast<std::vector<HMONITOR>*>(p);
        if (mon!=list.front()) list.push_back(mon);
        return TRUE;
    },reinterpret_cast<LPARAM>(&m.displays));
    const auto owner=CreateWindowExW(WS_EX_TOOLWINDOW,L"STATIC",L"",WS_POPUP,0,0,1,1,nullptr,nullptr,nullptr,nullptr);
    check(owner!=nullptr);
    std::vector<WindowItem> items;
    std::vector<WINDOWPLACEMENT> original;
    for (int i=0;i<(m.displays.size()>1?5:4);++i) {
        auto& window=items.emplace_back();
        window.monitor=i==4?m.displays[1]:primary;
        MONITORINFO info{sizeof(info)};
        check(GetMonitorInfoW(window.monitor,&info)!=FALSE);
        window.isMinimized=i==1 || i==2;
        window.isActive=i==0;
        window.stageParked=i==1;
        window.title=L"预览 · "+std::to_wstring(i+1);
        window.exePath=i==1?L"B.exe":L"A.exe";
        window.icon=LoadIconW(nullptr,IDI_INFORMATION);
        window.handle=CreateWindowExW(WS_EX_APPWINDOW,L"STATIC",window.title.c_str(),WS_OVERLAPPEDWINDOW,
            info.rcMonitor.left+32*i,info.rcMonitor.top+24*i,460+i*80,320,nullptr,nullptr,nullptr,nullptr);
        check(window.handle!=nullptr);
        GetWindowThreadProcessId(window.handle,&window.processId);
        ShowWindow(window.handle,window.isMinimized?SW_SHOWMINNOACTIVE:SW_SHOWNOACTIVATE);
        WINDOWPLACEMENT placement{sizeof(placement)};
        check(GetWindowPlacement(window.handle,&placement)!=FALSE);
        original.push_back(placement);
    }
    m.SetWindows(items);
    DockPalette palette;
    MissionControl preview;
    WPARAM prior{};
    auto open=[&](MissionScope scope,bool animate) {
        const auto t=Clock::now();
        check(!preview.Active() && preview.Show(owner,m,palette,scope,animate));
        const auto opened=Clock::now();
        check(preview.Active() && !preview.Pending(prior) && preview.Moving()==animate && preview.Scope()==scope);
        for (auto screen:m.displays) {
            auto h=host(screen);
            check(h && IsWindowVisible(h) && (GetWindowLongPtrW(h,GWL_EXSTYLE)&WS_EX_TOOLWINDOW));
        }
        for (int ms:{0,65,130,190,260}) preview.Tick(Clock::now()+std::chrono::milliseconds(ms));
        check(!preview.Moving());
        std::printf("show transparent=%d animate=%d: %.1f ms, ticks %.1f ms\n",
            palette.transparent,animate,std::chrono::duration<double,std::milli>(opened-t).count(),
            std::chrono::duration<double,std::milli>(Clock::now()-opened).count());
        return host(primary);
    };
    auto close=[&](HWND expected) {
        MSG msg{};
        check(PeekMessageW(&msg,owner,missionDone,missionDone,PM_REMOVE)!=FALSE);
        check(preview.Pending(msg.wParam));
        prior=msg.wParam;
        const auto choice=preview.Close();
        check(!preview.Active() && !preview.Pending(msg.wParam) && !host(primary));
        check(expected?(choice.selected && choice.window==expected && choice.Valid()):!choice.selected);
        for (size_t i=0;i<items.size();++i) {
            const auto& w=items[i];
            if (!w.handle) continue;
            WINDOWPLACEMENT after{sizeof(after)};
            check(GetWindowPlacement(w.handle,&after) && EqualRect(&after.rcNormalPosition,&original[i].rcNormalPosition));
            check(!!IsIconic(w.handle)==w.isMinimized);
        }
    };
    const auto first=open(MissionScope::All,true);
    RECT area{};
    check(GetClientRect(first,&area)!=FALSE);
    const auto layout=MissionLayout::Arrange(area.right,area.bottom,int(dpi::Window(first)),{});
    click(first,{layout.current.x+10,layout.current.y+10});
    check(preview.Scope()==MissionScope::Current);
    SendMessageW(first,WM_KEYDOWN,VK_RIGHT,0);
    SendMessageW(first,WM_KEYDOWN,VK_RETURN,0);
    close(items[2].handle);
    auto h=open(MissionScope::Current,false);
    click(h,{layout.all.x+10,layout.all.y+10});
    check(preview.Scope()==MissionScope::All);
    SendMessageW(h,WM_KEYDOWN,VK_TAB,0);
    SendMessageW(h,WM_KEYDOWN,VK_RETURN,0);
    close(items[1].handle);
    h=open(MissionScope::All,true);
    SendMessageW(h,WM_KEYDOWN,VK_ESCAPE,0);
    close(nullptr);
    if (items.size()>4) {
        h=open(MissionScope::All,false);
        SendMessageW(h,WM_KEYDOWN,VK_END,0);
        SendMessageW(h,WM_KEYDOWN,VK_TAB,0);
        SendMessageW(h,WM_KEYDOWN,VK_RETURN,0);
        close(items[4].handle);
    }
    check(preview.Show(owner,m,palette,MissionScope::All,true));
    h=host(primary);
    check(preview.Moving());
    SendMessageW(h,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(1,1));
    check(!preview.Moving() && GetCapture()==h);
    check(DestroyWindow(items[1].handle)!=FALSE);
    items[1].handle=nullptr;
    preview.CheckSources();
    SendMessageW(h,WM_LBUTTONUP,0,MAKELPARAM(1,1));
    check(!GetCapture() && preview.Active());
    SendMessageW(h,WM_KEYDOWN,VK_RIGHT,0);
    SendMessageW(h,WM_KEYDOWN,VK_RETURN,0);
    close(items[2].handle);
    m.SetWindows(items);
    const auto process=GetCurrentProcess();
    const auto gdi=GetGuiResources(process,GR_GDIOBJECTS),user=GetGuiResources(process,GR_USEROBJECTS);
    for (int i=0;i<12;++i) {
        palette.transparent=i%2==0;
        h=open(MissionScope::All,i%2==0);
        preview.SetScope(MissionScope::Current);
        preview.SetScope(MissionScope::All);
        click(h,{1,1});
        close(nullptr);
    }
    const auto gd=GetGuiResources(process,GR_GDIOBJECTS),us=GetGuiResources(process,GR_USEROBJECTS);
    std::printf("screens %zu, GDI %lu to %lu, USER %lu to %lu\n",m.displays.size(),gdi,gd,user,us);
    check(gd<=gdi+2 && us<=user+2);
    // 重排前选中主屏最后一张，前面的窗口退出时，回车必须仍打开原来的目标。
    h=open(MissionScope::All,false);
    SendMessageW(h,WM_KEYDOWN,VK_END,0);
    check(DestroyWindow(items[2].handle)!=FALSE);
    items[2].handle=nullptr;
    preview.CheckSources();
    SendMessageW(h,WM_KEYDOWN,VK_RETURN,0);
    close(items[3].handle);
    m.SetWindows(items);
    if (items.size()>4) {
        h=open(MissionScope::All,false);
        SendMessageW(h,WM_KEYDOWN,VK_END,0);
        SendMessageW(h,WM_KEYDOWN,VK_TAB,0);
        check(DestroyWindow(items[3].handle)!=FALSE);
        items[3].handle=nullptr;
        preview.CheckSources();
        SendMessageW(h,WM_KEYDOWN,VK_RETURN,0);
        close(items[4].handle);
    }
    m.SetWindows({});
    h=open(MissionScope::All,false);
    click(h,{layout.close.x+10,layout.close.y+10});
    close(nullptr);
    for (auto& w:items) if (w.handle) DestroyWindow(w.handle);
    DestroyWindow(owner);
}
}
int main() {
    auto name=L"Lume.Mission.Tests."+std::to_wstring(GetCurrentProcessId());
    const auto original=GetThreadDesktop(GetCurrentThreadId());
    const auto desk=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
    if (!desk || !SetThreadDesktop(desk)) return 77;
    wchar_t current[120]{};
    DWORD length{};
    if (!GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()),UOI_NAME,current,sizeof(current),&length) ||
        name!=current) return 77;
    ImmDisableIME(GetCurrentThreadId());
    const auto initialized=OleInitialize(nullptr);
    Gdiplus::GdiplusStartupInput setup;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token,&setup,nullptr)!=Gdiplus::Ok) return 2;
    int result=0;
    try {paint();test();}
    catch(const std::exception& e) {std::fprintf(stderr,"%s\n",e.what());result=1;}
    Gdiplus::GdiplusShutdown(token);
    if (SUCCEEDED(initialized)) OleUninitialize();
    SetThreadDesktop(original);
    CloseDesktop(desk);
    return result;
}
