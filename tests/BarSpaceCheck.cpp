// 默认仅验证几何。--inspect 只读取现状；--live [逻辑宽度] 才会临时申请工作区。
#include "Services/BarSpace.h"
#include "Services/StageSpace.h"
#include "Services/ShellVisibility.h"
#include "Services/ShellOwnership.h"
#include <future>
#include <shellscalingapi.h>
#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
using lume::BarSpace;
using lume::StageSpace;
using Request=BarSpace::SideRequest;
constexpr wchar_t placeholder[]=L"Lume.WorkArea.Placeholder.2";
constexpr UINT changed=WM_APP+110;
unsigned callbacks{},workChanges{};

void Require(bool ok,const char* message) {
    if (!ok) throw std::runtime_error(message);
}
bool Same(RECT a,RECT b) {return !!EqualRect(&a,&b);}
bool Empty(RECT r) {return !!IsRectEmpty(&r);}

RECT Inset(RECT area,int width,bool right) {
    if (right) area.right-=width;
    else area.left+=width;
    return area;
}
RECT Strip(RECT area,int width,bool right) {
    if (right) area.left=area.right-width;
    else area.right=area.left+width;
    return area;
}

// 只比较几何，不调用系统工作区写入接口。模拟切边中途退出及第三方改边后的保护进程恢复。
void CheckAnchor(const MONITORINFO& info,int width,bool right) {
    using lume::ShellVisibility;
    const auto base=info.rcWork;
    const auto mine=Inset(base,width,right);
    const auto other=Inset(base,width,!right);
    const int leftWidth=right?0:width,rightWidth=right?width:0;
    auto current=info;
    Require(Same(ShellVisibility::InsetArea(info,0,0,width,right),mine),"wrong guarded reservation");
    current.rcWork=mine;
    Require(Same(ShellVisibility::InsetArea(current,leftWidth,rightWidth,width,right),mine),"guarded drift");
    Require(Same(ShellVisibility::InsetArea(current,leftWidth,rightWidth,width,!right),other),"both edges occupied");
    Require(Same(ShellVisibility::InsetArea(current,leftWidth,rightWidth,0,false),base),"guarded restore");
    Require(Same(ShellVisibility::InsetArea(current,width,width,0,false),base),"interrupted side switch");
    Require(Empty(ShellVisibility::InsetArea(current,0,0,width,right)),"overrode unowned tool");
    current.rcWork=Inset(mine,37,!right);
    Require(Same(ShellVisibility::InsetArea(current,leftWidth,rightWidth,0,false),Inset(base,37,!right)),
            "removed opposite tool");
    Require(Empty(ShellVisibility::InsetArea(current,leftWidth,rightWidth,width,!right)),"switch over third-party tool");
    current.rcWork=Inset(mine,37,right);
    Require(Same(ShellVisibility::InsetArea(current,leftWidth,rightWidth,0,false),current.rcWork),
            "removed external reservation");
    Require(Empty(ShellVisibility::InsetArea(info,0,0,base.right-base.left-319,right)),"narrow guarded work area");
}

void CheckMaximized(RECT screen,int dpi,bool right) {
    const auto frame=BarSpace::MaximizedFrame;
    for (int taskbar:{40,48}) for (bool menu:{false,true}) for (bool dock:{false,true})
        for (bool side:{false,true}) {
        RECT before=screen;
        before.bottom-=MulDiv(taskbar,dpi,96);
        RECT after=before;
        if (menu) after.top+=MulDiv(28,dpi,96);
        if (dock) after.bottom=screen.bottom-MulDiv(68,dpi,96);
        if (side) after=Inset(after,MulDiv(186,dpi,96),right);
        if (Same(before,after)) {
            Require(Empty(frame(before,after,before,before,dpi,true)),"disabled bars resized a window");
            continue;
        }
        const int border=MulDiv(8,dpi,96);
        RECT oldOuter=before,newOuter=after;
        InflateRect(&oldOuter,border,border);
        InflateRect(&newOuter,border,border);
        for (bool zoomed:{true,false}) {
            Require(Same(frame(before,after,before,before,dpi,zoomed),after),"startup: missed old work area");
            Require(Same(frame(before,after,oldOuter,before,dpi,zoomed),newOuter),"startup: lost resize border");
            Require(Empty(frame(before,after,newOuter,after,dpi,zoomed)),"startup: resized twice");
            Require(Same(frame(after,before,newOuter,after,dpi,zoomed),oldOuter),"exit: lost resize border");
            Require(Empty(frame(before,after,screen,screen,dpi,zoomed)),"startup: changed full screen");
            if (menu && dock) {
                auto partial=before;
                partial.top=after.top;
                Require(Same(frame(before,after,partial,partial,dpi,zoomed),after),"startup: partial app resize");
            }
            auto snapped=before;
            snapped.right=(before.left+before.right)/2;
            Require(Empty(frame(before,after,snapped,snapped,dpi,zoomed)),"startup: moved snapped window");
        }
        auto inner=before;
        InflateRect(&inner,-border,-border);
        Require(Same(frame(before,after,before,inner,dpi,false),after),"startup: missed custom outer frame");
        Require(Empty(frame(before,after,inner,inner,dpi,false)),"startup: moved ordinary window");
        Require(Empty(frame(before,after,before,before,0,true)),"invalid display scaling");
    }
}

void Logic() {
    BarSpace idle;
    Require(idle.Settle() && !idle.Failed(),"idle workspace was pending");
    Require(!idle.Apply(nullptr,changed,96,false) && idle.Failed() && !idle.Settle(),"invalid host accepted");
    idle.Restore();
    Require(idle.Settle() && !idle.Failed(),"release did not clear startup failure");
    const auto screen=reinterpret_cast<HMONITOR>(UINT_PTR{1});
    unsigned cases{};
    for (RECT bounds:{RECT{0,0,2560,1440},RECT{-1920,-320,0,760},RECT{380,-1920,1460,0},RECT{2560,0,4480,3072}}) {
        for (int dpi:{96,120,144,168,192,240,288}) for (const bool right:{false,true}) {
            CheckMaximized(bounds,dpi,right);
            const Request rail{screen,186,nullptr,right};
            const int width=MulDiv(rail.width,dpi,96);
            MONITORINFO bare{sizeof(bare),bounds,bounds};
            bare.rcWork.top+=MulDiv(28,dpi,96);
            bare.rcWork.bottom-=MulDiv(68,dpi,96);
            CheckAnchor(bare,width,right);
            for (int occupied:{0,42,300}) {
                auto info=bare;
                const auto base=info.rcWork=Inset(bare.rcWork,occupied,right);
                const auto want=Strip(base,width,right);
                auto previous=rail.Proposal(info,base,{},dpi);
                Require(Same(previous,want),"wrong initial position");
                Require(Same(rail.Proposal(info,base,previous,dpi),want),"stale work area stole a prior reservation");
                info.rcWork=Inset(base,width,right);
                for (int i=0;i<20;++i) {
                    previous=rail.Proposal(info,i%2?base:info.rcWork,previous,dpi);
                    Require(Same(previous,want),"repeat query drifted");
                }
                auto resized=Request{screen,144,nullptr,right}.Proposal(info,info.rcWork,previous,dpi);
                Require(Same(resized,Strip(base,MulDiv(144,dpi,96),right)),"change of width accumulated");
                Require(Same(rail.Proposal(info,info.rcWork,previous,96),Strip(base,186,right)),"change of scale accumulated");
                auto withOther=info;
                withOther.rcWork=Inset(info.rcWork,width,right);
                if (!Empty(withOther.rcWork)) {
                    auto moved=rail.Proposal(withOther,info.rcWork,previous,dpi);
                    Require(Same(moved,Strip(info.rcWork,width,right)),"another toolbar of equal width was deducted");
                }
                Require(Empty(rail.Proposal(info,{6000,0,6200,200},previous,dpi)),"wrong monitor");
                Require(Empty(Request{nullptr,186,nullptr,right}.Proposal(info,base,{},dpi)),"no screen");
                for (int w:{0,-1,std::numeric_limits<int>::max()})
                    Require(Empty(Request{screen,w,nullptr,right}.Proposal(info,base,{},dpi)),"invalid width");
                Require(Empty(rail.Proposal(info,Strip(base,90,right),{},dpi)),"insufficient work area");
                const auto fitted=Inset(bounds,occupied+width,right);
                const bool usable=fitted.right-fitted.left>=320;
                Require(Same(StageSpace::Frame(bounds,want,bounds,bounds,right),usable?fitted:RECT{}),"fullscreen edge");
                auto shadow=bounds;
                InflateRect(&shadow,8,8);
                auto shadowFit=fitted;
                InflateRect(&shadowFit,8,8);
                Require(Same(StageSpace::Frame(bounds,want,shadow,bounds,right),usable?shadowFit:RECT{}),"border compensation");
                auto spanning=Inset(bounds,-640,right);
                Require(Empty(StageSpace::Frame(bounds,want,spanning,spanning,right)),"multi-screen frame affected");
                Require(Empty(StageSpace::Frame(bounds,want,base,base,right)),"ordinary window affected");
                Require(Empty(StageSpace::Frame(bounds,{},bounds,bounds,right)),"disabled reservation");
                Require(Empty(StageSpace::Frame(bounds,bounds,bounds,bounds,right)),"no remaining space");
                ++cases;
            }
        }
    }
    std::printf("Geometry passed for %u side configurations and %u startup layouts.\n",cases,cases/3*16);
}

struct Display {
    HMONITOR screen{};
    MONITORINFO before{sizeof(MONITORINFO)};
    int dpi{96};
    RECT base{};
};
std::vector<Display> Screens() {
    std::vector<Display> all;
    EnumDisplayMonitors(nullptr,nullptr,[](HMONITOR h,HDC,LPRECT,LPARAM data)->BOOL {
        auto& list=*reinterpret_cast<std::vector<Display>*>(data);
        Display d{h};
        if (!GetMonitorInfoW(h,&d.before)) return FALSE;
        UINT x=96,y=96;
        if (SUCCEEDED(GetDpiForMonitor(h,MDT_EFFECTIVE_DPI,&x,&y))) d.dpi=static_cast<int>(x);
        if (d.before.dwFlags&MONITORINFOF_PRIMARY) list.insert(list.begin(),d);
        else list.push_back(d);
        return TRUE;
    },reinterpret_cast<LPARAM>(&all));
    Require(!all.empty() && (all.front().before.dwFlags&MONITORINFOF_PRIMARY),"no primary screen");
    return all;
}
void Inspect() {
    size_t index{};
    for (const auto& display:Screens()) {
        const auto& s=display.before.rcMonitor;
        const auto& w=display.before.rcWork;
        std::printf("Screen %zu  dpi=%d  bounds=[%ld,%ld,%ld,%ld]  work=[%ld,%ld,%ld,%ld]\n",
            ++index,display.dpi,s.left,s.top,s.right,s.bottom,w.left,w.top,w.right,w.bottom);
        HWND slot{};
        while ((slot=FindWindowExW(nullptr,slot,placeholder,nullptr))) {
            RECT r{};
            if (!GetWindowRect(slot,&r) || MonitorFromWindow(slot,MONITOR_DEFAULTTONULL)!=display.screen ||
                r.right-r.left<=1 || r.bottom-r.top<=1) continue;
            std::printf("  Placeholder [%ld,%ld,%ld,%ld]  size=%ld x %ld\n",
                r.left,r.top,r.right,r.bottom,r.right-r.left,r.bottom-r.top);
        }
    }
}

LRESULT CALLBACK Observe(HWND hwnd,UINT msg,WPARAM w,LPARAM l) {
    if (msg==changed) {++callbacks;return 0;}
    if (msg==WM_SETTINGCHANGE && w==SPI_SETWORKAREA) ++workChanges;
    return DefWindowProcW(hwnd,msg,w,l);
}
void Pump(DWORD ms) {
    const auto end=GetTickCount64()+ms;
    for (;;) {
        MSG event{};
        while (PeekMessageW(&event,nullptr,0,0,PM_REMOVE)) DispatchMessageW(&event);
        const auto now=GetTickCount64();
        if (now>=end) return;
        MsgWaitForMultipleObjects(0,nullptr,FALSE,static_cast<DWORD>(end-now),QS_ALLINPUT);
    }
}
struct Window {
    HWND hwnd{};
    ~Window() {if (hwnd) DestroyWindow(hwnd);}
};

// 仅使用测试进程自己的透明宿主和子窗口。模拟宿主临时隐藏、旧实例退出、
// 用户原本已隐藏图标的情况，不查找或改变真实的资源管理器窗口。
void RecoveryCheck() {
    using namespace lume::shell;
    constexpr wchar_t key[]=L"Lume.ShellVisibility.Owner.2";
    const DWORD pid=GetCurrentProcessId();
    Window host{CreateWindowExW(WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW,
        L"STATIC",L"",WS_POPUP,0,0,2,2,nullptr,nullptr,nullptr,nullptr)};
    Require(host.hwnd && SetLayeredWindowAttributes(host.hwnd,0,0,LWA_ALPHA),"recovery host failed");
    Window child{CreateWindowExW(0,L"STATIC",L"",WS_CHILD,0,0,1,1,host.hwnd,nullptr,nullptr,nullptr)};
    const HWND h=child.hwnd;
    auto show=[](HWND target,bool visible) {
        constexpr UINT flags=SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOZORDER;
        Require(SetWindowPos(target,nullptr,0,0,0,0,flags|(visible?SWP_SHOWWINDOW:SWP_HIDEWINDOW))!=FALSE,
                "fixture visibility failed");
    };
    show(host.hwnd,true);
    Require(!IsHidden(nullptr) && !IsHidden(host.hwnd),"transparent non-taskbar mistaken for a hidden bar");
    Require(h && IsHidden(h) && Hide(h,pid) && !GetPropW(h,key) && Release(h,pid) && !IsWindowVisible(h),
            "originally hidden window claimed or shown");
    show(h,true);
    Require(!IsHidden(h) && Hide(h,pid) && !IsWindowVisible(h) && IsHidden(h) && GetPropW(h,key),
            "hidden window not protected");
    Require(Reclaim(h)==Recovery::InUse && Release(h,pid+1) && !IsWindowVisible(h) && GetPropW(h,key),
            "another instance removed an active marker");
    show(host.hwnd,false);
    Require(!Release(h,pid) && GetPropW(h,key),"marker cleared before the host was visible");
    show(host.hwnd,true);
    Require(Release(h,pid) && IsWindowVisible(h) && !GetPropW(h,key) && Release(h,pid),
            "retry or repeat release failed");
    Require(Hide(h,pid),"could not prepare delayed window");
    // 主线程暂不处理消息，异步显示请求先返回。仅投递成功时必须保留标记。
    const bool early=std::async(std::launch::async,[&]{return Release(h,pid);}).get();
    Require(!early && GetPropW(h,key),"unprocessed asynchronous show lost its marker");
    Pump(30);
    Require(Release(h,pid) && IsWindowVisible(h) && !GetPropW(h,key),"delayed visibility not confirmed");
    // 用结束但仍持有句柄的测试进程模拟旧版标记，避免依赖未占用的进程号。
    wchar_t file[32768]{};
    Require(GetModuleFileNameW(nullptr,file,32768)!=0,"test image unavailable");
    auto cmd=L"\""+std::wstring(file)+L"\" --retired-owner";
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    Require(CreateProcessW(file,cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,
                           &startup,&process)!=FALSE,"old owner fixture failed");
    CloseHandle(process.hThread);
    const auto wait=WaitForSingleObject(process.hProcess,5000);
    show(h,false);
    const auto marker=reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(process.dwProcessId));
    const bool restored=wait==WAIT_OBJECT_0 && SetPropW(h,key,marker) && Reclaim(h)==Recovery::Done;
    CloseHandle(process.hProcess);
    Require(restored && IsWindowVisible(h) && !IsHidden(h) && !GetPropW(h,key),"legacy owner recovery failed");
    std::puts("Shell ownership, initially hidden windows, retry, and orphan marker recovery passed.");
}

void VerifyMaximized(HMONITOR screen,RECT work) {
    // 透明、无标题、不激活的本进程窗口。只测量水平边界，保留系统标题栏和阴影。
    // 工具窗口可以忽略系统工作区，需要用普通顶层窗口验证最大化。
    Window test{CreateWindowExW(WS_EX_NOACTIVATE|WS_EX_LAYERED|WS_EX_TRANSPARENT,
        L"STATIC",L"",WS_OVERLAPPEDWINDOW|WS_MAXIMIZE,work.left+10,work.top+10,200,180,
        nullptr,nullptr,nullptr,nullptr)};
    Require(test.hwnd && SetLayeredWindowAttributes(test.hwnd,0,0,LWA_ALPHA),"test window failed");
    ShowWindow(test.hwnd,SW_SHOWNA);
    Pump(50);
    RECT client{};
    Require(IsZoomed(test.hwnd) && MonitorFromWindow(test.hwnd,MONITOR_DEFAULTTONULL)==screen &&
            GetClientRect(test.hwnd,&client),"test window not maximized on expected screen");
    MapWindowPoints(test.hwnd,nullptr,reinterpret_cast<POINT*>(&client),2);
    std::printf("  Maximized client [%ld,%ld,%ld,%ld]\n",client.left,client.top,client.right,client.bottom);
    Require(std::abs(client.left-work.left)<=3 && std::abs(client.right-work.right)<=3,
            "maximized client exceeded reserved work area");
}

// 被动观察运行中的微光。测试期间各屏分别收起、展开一次预览即可，不写任何偏好。
int Follow() {
    if (!FindWindowW(L"Lume.Desktop.Board.1",nullptr)) return 77;
    const auto screens=Screens();
    struct Probe {
        Window window;
        HMONITOR screen{};
        RECT restore{},start{},last{};
        unsigned changes{};
    };
    std::vector<Probe> samples(screens.size()*2);
    size_t index{};
    for (const auto& d:screens) for (const bool native:{true,false}) {
        auto& p=samples[index++];
        p.screen=d.screen;
        p.start=p.last=d.before.rcWork;
        auto& h=p.window.hwnd;
        DWORD style=native?WS_OVERLAPPEDWINDOW:WS_THICKFRAME|WS_MINIMIZEBOX|WS_MAXIMIZEBOX;
        h=CreateWindowExW(WS_EX_NOACTIVATE|WS_EX_LAYERED|WS_EX_TRANSPARENT,L"STATIC",L"",style|WS_MAXIMIZE,
            p.start.left+34,p.start.top+36,400,240,nullptr,nullptr,nullptr,nullptr);
        Require(h && SetLayeredWindowAttributes(h,0,0,LWA_ALPHA),"follow fixture failed");
        ShowWindow(h,SW_SHOWNA);
        WINDOWPLACEMENT pos{sizeof(pos)};
        Require(IsZoomed(h) && GetWindowPlacement(h,&pos),"fixture not maximized");
        p.restore=pos.rcNormalPosition;
    }
    const auto end=GetTickCount64()+12000;
    while (GetTickCount64()<end) {
        Pump(30);
        bool settled=true;
        for (auto& p:samples) {
            MONITORINFO info{sizeof(info)};
            Require(GetMonitorInfoW(p.screen,&info)!=0,"monitor disconnected");
            if (!Same(p.last,info.rcWork)) {
                Require(p.last.top==info.rcWork.top && p.last.bottom==info.rcWork.bottom,"unrelated work edge changed");
                ++p.changes;
                p.last=info.rcWork;
                Pump(70);
            }
            RECT client{};
            const auto h=p.window.hwnd;
            WINDOWPLACEMENT pos{sizeof(pos)};
            Require(IsZoomed(h) && GetWindowPlacement(h,&pos) && GetClientRect(h,&client),"maximized flag changed");
            // 普通顶层窗口的还原位置相对工作区。比较前先换算到原来同一个坐标系。
            OffsetRect(&pos.rcNormalPosition,p.last.left-p.start.left,p.last.top-p.start.top);
            if (!Same(pos.rcNormalPosition,p.restore)) {
                const auto& a=p.restore;
                const auto& b=pos.rcNormalPosition;
                std::fprintf(stderr,"probe %td: (%ld,%ld,%ld,%ld) -> (%ld,%ld,%ld,%ld), left %ld -> %ld\n",
                    &p-samples.data(),a.left,a.top,a.right,a.bottom,b.left,b.top,b.right,b.bottom,p.start.left,p.last.left);
                throw std::runtime_error("normal placement changed");
            }
            MapWindowPoints(h,nullptr,reinterpret_cast<POINT*>(&client),2);
            if (std::abs(client.left-p.last.left)>3 || std::abs(client.right-p.last.right)>3) {
                std::fprintf(stderr,"expected %ld..%ld, got %ld..%ld after %u changes\n",
                             p.last.left,p.last.right,client.left,client.right,p.changes);
                throw std::runtime_error("maximized window missed a side edge");
            }
            settled&=p.changes>=2 && Same(p.last,p.start);
        }
        if (settled) {
            std::printf("%zu maximized windows followed their work areas and preserved normal placement.\n",samples.size());
            return 0;
        }
    }
    throw std::runtime_error("toggle the rails on each display and back to complete the follow test");
}

void VerifyFullscreen(const Display& d,bool right) {
    using Result=StageSpace::Result;
    const auto screen=d.before.rcMonitor;
    const auto width=MulDiv(StageSpace::width,d.dpi,96);
    const auto bar=Strip(screen,width,right);
    const auto target=Inset(screen,width,right);
    const auto alternate=Strip(screen,width,!right);
    const DWORD pid=GetCurrentProcessId();
    // 本进程的透明测试窗口。显示时不激活，不要求焦点，也不更改系统工作区。
    Window test{CreateWindowExW(WS_EX_LAYERED|WS_EX_TRANSPARENT,L"STATIC",L"",WS_POPUP,
        screen.left,screen.top,screen.right-screen.left,screen.bottom-screen.top,nullptr,nullptr,nullptr,nullptr)};
    Require(test.hwnd && SetLayeredWindowAttributes(test.hwnd,0,0,LWA_ALPHA),"fullscreen fixture failed");
    ShowWindow(test.hwnd,SW_SHOWNOACTIVATE);
    Pump(34);
    auto position=[&](RECT rect) {
        RECT bounds{};
        return GetWindowRect(test.hwnd,&bounds) && Same(bounds,rect);
    };
    auto move=[&](RECT r) {
        Require(SetWindowPos(test.hwnd,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,
                             SWP_NOACTIVATE|SWP_NOZORDER)!=FALSE,"fixture reposition failed");
    };
    StageSpace managed;
    auto fit=[&](bool full) {return managed.Fit(test.hwnd,pid,d.screen,bar,full,right);};
    Require(position(screen) && fit(false)==Result::Native,"unexpected initial geometry");
    Require(managed.Fit(test.hwnd,pid+1,d.screen,bar,true,right)==Result::Native && position(screen),"foreign pid");
    Require(fit(true)==Result::Fitted && position(target),"fullscreen did not respect the strip");
    auto shorter=bar;
    shorter.top+=28;
    shorter.bottom-=68;
    Require(managed.Fit(test.hwnd,pid,d.screen,shorter,false,right)==Result::Fitted &&
            !managed.RecheckDelay(test.hwnd),"top or bottom adjustment disturbed the strip");
    for (int n=0;n<12;++n) Require(fit(false)==Result::Fitted && position(target),"repeated resize drifted");
    Require(managed.Changes()==1 && managed.Count()==1,"redundant fullscreen resize");
    managed.Restore();
    Require(position(screen) && !managed.Count(),"fullscreen geometry not restored");
    Require(fit(true)==Result::Fitted && position(target),"second fit");
    auto changedByUser=target;
    changedByUser.top+=87;
    move(changedByUser);
    managed.Restore();
    Require(position(changedByUser),"overrode user resize");
    move(screen);
    Pump(25);
    Require(fit(true)==Result::Fitted,"third fit");
    move(screen);
    for (int n=0;n<12;++n) Require(fit(true)==Result::Rejected && position(screen),"fought application resize");
    Require(managed.Rejections()==1 && managed.Changes()==3,"application resize loop");
    managed.Restore();
    // 跨线程的异步尺寸改变必须先进入等待状态，窗口线程处理后再确认，不能阻塞界面。
    auto pending=std::async(std::launch::async,[&] {
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        return fit(true);
    });
    const auto first=pending.get();
    Require(first==Result::Pending || first==Result::Fitted,"async fit not started");
    if (first==Result::Pending) Require(managed.RecheckDelay(test.hwnd)>0,"no confirmation timer");
    Pump(55);
    Require(position(target) && fit(false)==Result::Fitted && !managed.RecheckDelay(test.hwnd),"async fit not confirmed");
    BarSpace empty;
    managed.Reconcile(empty);
    Require(position(screen) && !managed.Count(),"turning off the strip did not restore fullscreen");
    Pump(25);
    Require(fit(true)==Result::Fitted && position(target),"fit before switching side");
    const auto before=managed.Changes();
    Require(managed.Fit(test.hwnd,pid,d.screen,alternate,false,!right)==Result::Fitted &&
            position(Inset(screen,width,!right)) && managed.Changes()==before+1,"changed edge kept old margin");
    Require(fit(false)==Result::Fitted && position(target) && managed.Changes()==before+2,"edge change accumulated");
    auto switchSide=[&] {return managed.Fit(test.hwnd,pid,d.screen,alternate,false,!right);};
    const auto asyncSwitch=std::async(std::launch::async,[&] {
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        return switchSide();
    }).get();
    Require(asyncSwitch==Result::Fitted || asyncSwitch==Result::Pending,"asynchronous side switch rejected");
    const auto interim=switchSide();
    Require(interim==Result::Pending || interim==Result::Fitted,"lost previous target during side switch");
    Pump(55);
    Require(switchSide()==Result::Fitted && position(Inset(screen,width,!right)) && managed.Changes()==before+3,
            "asynchronous side switch missed its target");
    managed.Restore();
    Require(position(screen),"edge change distorted original fullscreen");
    Pump(25);
    Require(fit(true)==Result::Fitted && position(target),"fit before close");
    managed.Forget(test.hwnd);
    managed.Restore();
    Require(position(target) && !managed.Count(),"closed window record was reused");
    MONITORINFO after{sizeof(after)};
    Require(GetMonitorInfoW(d.screen,&after) && Same(after.rcWork,d.before.rcWork),"changed system work area");
    std::printf("  Fullscreen dpi=%d side=%s target=[%ld,%ld,%ld,%ld] reserve=%ld async=%d restored=1 retries=0\n",
        d.dpi,right?"right":"left",target.left,target.top,target.right,target.bottom,bar.right-bar.left,first==Result::Pending);
}
void CheckWork(const Display& d,RECT expected) {
    MONITORINFO actual{sizeof(actual)};
    const auto end=GetTickCount64()+1600;
    do {
        if (GetMonitorInfoW(d.screen,&actual) && Same(actual.rcWork,expected)) return;
        Pump(25);
    } while (GetTickCount64()<end);
    const auto& r=actual.rcWork;
    std::fprintf(stderr,"Expected [%ld,%ld,%ld,%ld], observed [%ld,%ld,%ld,%ld]\n",
        expected.left,expected.top,expected.right,expected.bottom,r.left,r.top,r.right,r.bottom);
    throw std::runtime_error("unexpected work area");
}

int Live(int width) {
    if (FindWindowW(L"Lume.Desktop.Board.1",nullptr) || FindWindowW(placeholder,nullptr)) {
        std::puts("Live check skipped while Lume is running.");
        return 77;
    }
    auto screens=Screens();
    const auto& main=screens.front();
    WNDCLASSW wc{};
    wc.hInstance=GetModuleHandleW(nullptr);
    wc.lpfnWndProc=Observe;
    wc.lpszClassName=L"Lume.BarSpace.Check";
    Require(RegisterClassW(&wc)!=0,"observer registration failed");
    Window host{CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,wc.lpszClassName,L"",WS_POPUP,
        0,0,1,1,nullptr,nullptr,wc.hInstance,nullptr)};
    Require(host.hwnd!=nullptr,"observer creation failed");
    BarSpace bars;
    const auto apply=[&](std::span<const Request> requests) {
        Require(bars.Apply(host.hwnd,changed,main.dpi,false,requests),"primary toolbar negotiation failed");
    };
    const auto restore=[&] {
        bars.Restore();
        bars.Restore();
        Pump(100);
        for (const auto& d:screens) {
            CheckWork(d,d.before.rcWork);
            Require(Empty(bars.Side(d.screen)) && !bars.Right(d.screen),"side reservation survived restore");
        }
        Require(Empty(bars.Top()) && Empty(bars.Bottom()) && !FindWindowW(placeholder,nullptr),
                "orphan placeholder");
    };
    try {
        apply({});
        const auto top=bars.Top(),bottom=bars.Bottom();
        for (auto& d:screens) {
            d.base=d.before.rcWork;
            if (d.screen==main.screen) {
                d.base.top+=MulDiv(28,d.dpi,96);
                d.base.bottom-=MulDiv(68,d.dpi,96);
            }
            CheckWork(d,d.base);
        }
        const auto step=[&](const char* title,const std::vector<Request>& requests,bool maximize=false) {
            std::printf("%s\n",title);
            apply(requests);
            Pump(90);
            Require(Same(top,bars.Top()) && Same(bottom,bars.Bottom()),"primary top or bottom moved");
            for (const auto& d:screens) {
                const auto it=std::ranges::find(requests,d.screen,&Request::screen);
                const auto w=it==requests.end()?0:MulDiv(it->width,d.dpi,96);
                const bool right=w && it->right;
                const auto expected=Inset(d.base,w,right),side=Strip(d.base,w,right);
                const auto r=bars.Side(d.screen);
                std::printf("  dpi=%d  expectedWidth=%d  %s=[%ld,%ld,%ld,%ld]\n",
                            d.dpi,w,right?"right":"left",r.left,r.top,r.right,r.bottom);
                Require(right==bars.Right(d.screen) && (w?(r.left==side.left && r.right==side.right && !Empty(r)):Empty(r)),
                        "unexpected side reservation");
                CheckWork(d,expected);
                if (maximize) VerifyMaximized(d.screen,expected);
            }
        };
        std::vector<Request> all;
        for (const auto& d:screens) all.push_back({d.screen,width});
        step("Primary only",{all.front()});
        if (all.size()>1) step("Secondary only",{all[1]});
        step("All displays",all,true);
        for (size_t i=1;i<all.size();++i) all[i].right=true;
        step("Mixed left and right",all,true);
        all.front().right=true;
        step("All right",all,true);
        Pump(120);
        callbacks=workChanges=0;
        const auto started=GetTickCount64();
        for (int i=0;i<12;++i) {apply(all);Pump(12);}
        Pump(100);
        std::printf("12 repeated requests: %u callbacks, %u work area changes, %llu ms including waits\n",
                    callbacks,workChanges,GetTickCount64()-started);
        Require(callbacks<=1 && workChanges<=1,"repeated requests triggered a notification loop");
        all.front().width+=12;
        step("Resize primary",all);
        all.front().width=0;
        step("Release primary",all);
        step("Release all reservations",{});
        // 仅显式要求实测时登记系统应用栏。逐一验证三种模块组合，尤其是单独开启侧栏。
        for (unsigned mask=0;mask<8;++mask) {
            const bool menu=(mask&1)!=0,dock=(mask&2)!=0,side=(mask&4)!=0;
            const auto requests=std::span<const Request>(all.data(),side?1:0);
            all.front().width=width;
            all.front().right=false;
            Require(bars.Apply(host.hwnd,changed,main.dpi,false,requests,menu,dock),"independent module failed");
            Require(Empty(bars.Top())!=menu && Empty(bars.Bottom())!=dock &&
                    Empty(bars.Side(main.screen))!=side,"disabled module retained a reservation");
            auto expected=main.before.rcWork;
            if (menu) expected.top+=MulDiv(28,main.dpi,96);
            if (dock) expected.bottom-=MulDiv(68,main.dpi,96);
            if (side) expected.left+=MulDiv(width,main.dpi,96);
            CheckWork(main,expected);
        }
    } catch (...) {
        restore();
        throw;
    }
    restore();
    std::printf("Restored all %zu work areas.\n",screens.size());
    return 0;
}
} // namespace

int wmain(int argc,wchar_t** argv) {
    try {
        const std::wstring_view mode=argc>1?argv[1]:L"--logic";
        if (mode==L"--logic") {Logic();return 0;}
        if (mode==L"--retired-owner") return 0;
        if (mode==L"--recovery") {RecoveryCheck();return 0;}
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        if (mode==L"--inspect") {Inspect();return 0;}
        if (mode==L"--follow") return Follow();
        if (mode==L"--fullscreen") {
            for (const auto& d:Screens()) for (const bool right:{false,true}) VerifyFullscreen(d,right);
            return 0;
        }
        if (mode==L"--maximize") {
            for (const auto& d:Screens()) VerifyMaximized(d.screen,d.before.rcWork);
            return 0;
        }
        if (mode==L"--live" && argc<=3) {
            const int width=argc==3?_wtoi(argv[2]):186;
            Require(width>0 && width<4096,"invalid width");
            return Live(width);
        }
        std::puts("LumeBarCheck [--logic | --recovery | --inspect | --maximize | --follow | --fullscreen | --live [width]]");
        return 2;
    } catch (const std::exception& e) {
        std::fprintf(stderr,"BarSpace check failed: %s\n",e.what());
        return 1;
    }
}
