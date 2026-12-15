#include "Services/StageManager.h"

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
} // namespace

void TestStageManager() {
    using namespace lume;
    const GUID home{1}, work{2};
    const auto main = reinterpret_cast<HMONITOR>(UINT_PTR{1});
    const auto side = reinterpret_cast<HMONITOR>(UINT_PTR{2});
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
    CheckStage(stages.Enabled() && stages.Together(a, a2, home));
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
    stages.SetEnabled(true);
    stages.Join(a2, b, home);
    CheckStage(stages.Together(b, a2, home) && !stages.Together(b, a2, work));
    CheckStage(!stages.Together(a3, App(20, L"C:\\B.exe", side), home));
    stages.Join(c, d, home);
    stages.Join(c, a2, home);
    CheckStage(stages.Together(b, d, home));
    stages.Join(a, d, work);
    stages.Separate(a2, home);
    CheckStage(!stages.Together(a, b, home) && stages.Together(b, c, home));
    CheckStage(stages.Together(a, d, work));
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
