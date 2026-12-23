#include "Services/StageManager.h"
#include "src/Model.h"

#include <cstdio>
#include <cstdlib>
#include <source_location>

namespace {
using namespace lume;

void CheckStage(bool condition, std::source_location where = std::source_location::current()) {
    if (condition) return;
    std::fprintf(stderr, "台前调度测试失败，第 %u 行。\n", where.line());
    std::abort();
}

WindowItem App(DWORD pid, const wchar_t* path, HMONITOR screen) {
    WindowItem item;
    item.handle=reinterpret_cast<HWND>(static_cast<UINT_PTR>(pid));
    item.processId = pid;
    item.exePath = path;
    item.monitor = screen;
    return item;
}

HWND focus{};
unsigned reads{};
HWND WINAPI ReadDesktopFocus() {
    ++reads;
    return focus;
}

void CheckDialogs(HMONITOR screen) {
    Model m;
    m.displays={screen};
    m.stageMode=true;
    auto main=App(101,L"C:\\Editor.exe",screen);
    auto other=App(102,L"C:\\Other.exe",screen);
    auto run=App(103,L"C:\\Windows\\EXPLORER.EXE",screen);
    auto error=App(104,L"C:\\Alert.exe",screen);
    run.dialog=error.dialog=true;
    run.stageEligible=error.stageEligible=false;
    main.isActive=true;
    m.SetWindows({main,other});
    main.isActive=false;
    run.isActive=true;
    // 弹窗后面还有其他后台窗口，保留原台前而不能回退到枚举顺序。
    std::vector<WindowItem> next{run,other,main,error};
    m.PreserveFront(next,nullptr);
    m.SetWindows(next);
    CheckStage(m.FrontOn(screen)==&m.windows[2] && m.windows[2].stillOnStage && !m.windows[2].isActive);
    CheckStage(m.recent==std::vector<HWND>{main.handle});
    const auto rail=m.Rail(true,screen,800);
    CheckStage(rail.count==1 && rail.buttons.front().index==1);
    CheckStage(m.explorer==-1 && !m.DockIncludes(0) && m.DockIncludes(3) &&
               m.dockApps==std::vector<int>{2,1,3});

    // 原应用重新获焦，两个未关闭的弹窗都不会落入侧栏。
    next[0].isActive=false;
    next[2].isActive=true;
    m.PreserveFront(next,nullptr);
    m.SetWindows(next);
    CheckStage(m.FrontOn(screen)==&m.windows[2] && !m.windows[2].stillOnStage && m.Rail(true,screen,800).count==1);
    auto folder=App(105,run.exePath.c_str(),screen);
    auto copy=App(106,run.exePath.c_str(),screen);
    next={run,folder,copy};
    m.PreserveFront(next,nullptr,true);
    m.SetWindows(next);
    CheckStage(!m.windows[0].stillOnStage && m.FrontOn(screen)==&m.windows[1]);
    CheckStage(m.explorer==1 && m.dockApps==std::vector<int>{2} && m.DockMembers(1)==std::vector<int>{1,2});
}

void CheckDesktopIsolation(HMONITOR main,HMONITOR side) {
    Model m;
    m.displays={main,side};
    m.stageMode=true;
    auto local=App(41,L"C:\\Shared.exe",main);
    auto one=App(42,L"C:\\One.exe",side);
    auto two=App(43,L"C:\\Two.exe",side);
    auto remote=App(44,L"C:\\Shared.exe",main);
    for (auto* item:{&local,&one,&two,&remote})
        item->handle=reinterpret_cast<HWND>(static_cast<UINT_PTR>(item->processId));
    local.isActive=remote.isActive=true;
    std::vector<WindowItem> next{local,one,two};
    m.PreserveFront(next,nullptr);
    m.SetWindows(next,{remote});
    const std::vector<HWND> order{local.handle,one.handle,two.handle,remote.handle};
    CheckStage(m.order==order && m.recent==std::vector<HWND>{local.handle});
    CheckStage(!m.Rail(true,main,800).count && m.Rail(true,side,800).count==1);
    CheckStage(m.FrontOn(main)==&m.windows[0] && m.FrontOn(side)==&m.windows[1]);

    // 两扇副屏窗口固定到所有桌面，切换后堆叠顺序改变，复用句柄也不能沿用旧标记。
    next={remote,two,m.windows[1]};
    m.PreserveFront(next,nullptr,true);
    m.SetWindows(next,{local});
    CheckStage(m.order==order && m.recent==std::vector<HWND>{remote.handle});
    CheckStage(m.FrontOn(side)==&m.windows[1] && !m.windows[2].stillOnStage);
    const auto rail=m.Rail(true,side,800);
    CheckStage(rail.count==1 && rail.buttons.front().index==2);

    // 其他虚拟桌面的程序只供程序坞使用，不能提供前台、最近应用或侧栏条目。
    m.SetWindows({},{remote,two,one,local});
    CheckStage(m.order==order && m.recent.empty());
    CheckStage(!m.FrontOn(main) && !m.FrontOn(side));
    CheckStage(!m.Rail(true,main,800).count && !m.Rail(true,side,800).count);
    m.SetWindows({one},{local});
    CheckStage(m.order==std::vector<HWND>{local.handle,one.handle} && m.recent.empty());
}
} // namespace

void TestStageManager() {
    using namespace lume;
    const GUID home{1}, work{2};
    const auto main = reinterpret_cast<HMONITOR>(UINT_PTR{1});
    const auto side = reinterpret_cast<HMONITOR>(UINT_PTR{2});
    CheckDesktopIsolation(main,side);
    CheckDialogs(main);
    const auto a = App(10, L"C:\\A.exe", main);
    const auto a2 = App(11, L"c:\\a.EXE", main);
    const auto a3 = App(10, L"C:\\A.exe", side);
    const auto b = App(20, L"C:\\B.exe", main);
    const auto c = App(30, L"C:\\C.exe", main);
    const auto d = App(40, L"C:\\D.exe", main);
    CheckStage(SameApp(a, a2) && SameApp(a2, a3));
    CheckStage(!SameApp(a, b) && !SameApp({}, {}));
    CheckStage(SameApp(a, App(10, L"", main)));
    CheckStage(!SameApp(a, App(10, L"D:\\A.exe", main)));

    DesktopReveal reveal;
    auto hidden=a;
    hidden.isMinimized=true;
    std::vector<WindowItem> sample{hidden};
    CheckStage(reveal.Next(sample,home,false)==DesktopAction::RestoreAll);
    CheckStage(reveal.Next(sample,home,true)==DesktopAction::Zones);
    sample.push_back(b);
    CheckStage(reveal.Next(sample,home,false)==DesktopAction::Show);
    CheckStage(reveal.Next(sample,{},false)==DesktopAction::Zones);
    CheckStage(reveal.Next({},home,false)==DesktopAction::Zones);
    CheckStage(!reveal.Run(DesktopAction::RestoreAll,sample,home));

    StageManager stages;
    CheckStage(!stages.Enabled());
    const auto wallpaper=reinterpret_cast<HWND>(UINT_PTR{1});
    focus=wallpaper;
    reads=0;
    CheckStage(!stages.ParkDesktop(sample,main,home,wallpaper,ReadDesktopFocus) && !reads);
    stages.Join(a, b, home);
    CheckStage(!stages.Together(a, b, home));
    stages.SetEnabled(true);
    CheckStage(stages.Enabled() && stages.Together(a,a,home) && !stages.Together(a,a2,home));
    auto sibling=a;
    sibling.handle=reinterpret_cast<HWND>(UINT_PTR{90});
    CheckStage(SameApp(a,sibling) && !SameStageCard(a,sibling) && !stages.Together(a,sibling,home));
    auto reused=a;
    ++reused.processId;
    CheckStage(!SameStageCard(a,reused) && !stages.Together(a,reused,home));
    // 不把空焦点、切屏间隙、空快照或应用本身当成桌面点击。
    CheckStage(!stages.ParkDesktop(sample,main,home,nullptr,ReadDesktopFocus));
    CheckStage(!stages.ParkDesktop(sample,nullptr,home,wallpaper,ReadDesktopFocus));
    CheckStage(!stages.ParkDesktop(sample,main,{},wallpaper,ReadDesktopFocus));
    CheckStage(!stages.ParkDesktop(sample,main,home,wallpaper,nullptr));
    CheckStage(!stages.ParkDesktop({},main,home,wallpaper,ReadDesktopFocus));
    CheckStage(!reads);
    focus=nullptr;
    CheckStage(!stages.ParkDesktop(sample,main,home,wallpaper,ReadDesktopFocus));
    focus=wallpaper;
    sample.front().handle=wallpaper;
    CheckStage(!stages.ParkDesktop(sample,main,home,wallpaper,ReadDesktopFocus));
    sample.front().handle=nullptr;
    CheckStage(!stages.ParkDesktop(sample,side,home,wallpaper,ReadDesktopFocus));
    CheckStage(!stages.JustParked(b,home));
    CheckStage(!stages.Together(a, a3, home));
    stages.Join(a3, b, home);
    stages.Join(a, b, {});
    CheckStage(!stages.Together(a, b, home) && !stages.Together(a, b, {}));

    stages.Join(a, b, home);
    CheckStage(stages.Together(a,b,home) && !stages.Together(a2,b,home) &&
               !stages.Together(sibling,b,home) && !stages.Together(reused,b,home));
    stages.SetEnabled(true);
    stages.Join(a2, b, home);
    CheckStage(stages.Together(b, a2, home) && !stages.Together(b, a2, work));
    CheckStage(!stages.Together(a3, App(20, L"C:\\B.exe", side), home));
    stages.Join(c, d, home);
    stages.Join(c, a2, home);
    CheckStage(stages.Together(b, d, home));
    stages.Join(a, d, work);
    stages.Separate(a2, home);
    CheckStage(!stages.Together(a2,b,home) && stages.Together(a,b,home) && stages.Together(b,c,home));
    CheckStage(stages.Together(a, d, work));
    stages.Separate(a,home);
    CheckStage(!stages.Together(a,b,home) && stages.Together(a,d,work));
    stages.Separate(b, home);
    stages.Separate(c, home);
    CheckStage(!stages.Together(c, d, home));

    // 消息窗口不会成为前台，不接管桌面上任何真实应用。
    HWND own = CreateWindowW(L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    CheckStage(own != nullptr);
    auto probe = App(GetCurrentProcessId(), L"probe.exe", main);
    probe.handle = own;
    stages.Focus({probe}, own, home);
    stages.Focus({}, nullptr, home);
    sample={probe};
    CheckStage(!stages.ParkDesktop(sample,main,home,wallpaper,ReadDesktopFocus));
    CheckStage(!IsIconic(own));
    DestroyWindow(own);
    stages.SetEnabled(false);
    stages.SetEnabled(false);
    CheckStage(!stages.Enabled() && !stages.Together(a, d, work));
}
