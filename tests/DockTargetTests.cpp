#include "Services/DockTarget.h"

#include <cstdio>
#include <cstdlib>
#include <source_location>

namespace {
using namespace lume;

void CheckTarget(bool ok, std::source_location at = std::source_location::current()) {
    if (ok) return;
    std::fprintf(stderr,"程序坞目标测试失败，第 %u 行。\n",at.line());
    std::abort();
}

void Classic() {
    WindowItem app;
    app.exePath = L"C:\\Program Files (x86)\\示例应用\\Editor.exe";
    app.appName = L"编辑器";
    app.title = L"只保留在窗口中的文档标题";
    const auto pin = DockTarget::From(app);
    CheckTarget(pin.Valid() && pin.path == app.exePath && pin.appId.empty() && pin.name == app.appName);
    CheckTarget(pin.Matches(app));
    app.exePath = L"c:\\PROGRAM FILES (x86)\\示例应用\\editor.EXE";
    app.appName = L"新版编辑器";
    CheckTarget(pin.Matches(app) && pin.Same(DockTarget::From(app)));
    app.exePath = L"D:\\Editor.exe";
    CheckTarget(!pin.Matches(app) && !pin.Same(DockTarget::From(app)));
    app.appName = app.title;
    CheckTarget(DockTarget::From(app).name == L"Editor");
    app.appName = L"标题\t含换行\r\n";
    CheckTarget(DockTarget::From(app).name == L"Editor");
    app.appName = std::wstring(149,L'字') + L"\U0001f4dd";
    CheckTarget(DockTarget::From(app).name.size() == 149);
    app.appName.assign(200,L'字');
    CheckTarget(DockTarget::From(app).name.size() == 150);
    app.exePath = L"C:\\Windows\\System32\\ApplicationFrameHost.exe";
    CheckTarget(!DockTarget::From(app).Valid());
}

void Packaged() {
    WindowItem app;
    app.exePath = L"C:\\Apps\\Demo_1.0.0\\UI.exe";
    app.appId = L"Contoso.Demo_8wekyb3d8bbwe!Editor";
    app.appName = L"示例";
    const auto pin = DockTarget::From(app);
    CheckTarget(pin.Valid() && pin.appId == app.appId && pin.Matches(app));
    app.exePath = L"D:\\Apps\\Demo_2.0.0\\Updated.exe";
    CheckTarget(pin.Matches(app) && pin.Same(DockTarget::From(app)));
    app.exePath.clear();
    app.appName.clear();
    CheckTarget(pin.Matches(app) && pin.Same(DockTarget::From(app)) && !DockTarget::From(app).name.empty());
    // 一个包可以给使用同一个可执行文件的多个启动入口提供各自的图标。
    app.exePath = pin.path;
    app.appId = L"Contoso.Demo_8wekyb3d8bbwe!Viewer";
    CheckTarget(!pin.Matches(app) && !pin.Same(DockTarget::From(app)));
    app.appId.clear();
    CheckTarget(!pin.Matches(app) && !pin.Same(DockTarget::From(app)));
    for (auto bad : {L"Demo", L"Demo!App", L"Contoso.Demo_8wekyb3d8bbwe!..",
                     L"Contoso.Demo_8wekyb3d8bbwe!App!More", L"Contoso.Demo_8wekyb3d8bbwe!App\n",
                     L"Contoso.Demo_8wekyb3d8bbwe!App -open", L"shell:AppsFolder\\Demo!App"}) {
        app.appId = bad;
        CheckTarget(!DockTarget::From(app).Valid());
        CheckTarget(!DockTarget{app.exePath,bad,L"示例"}.Valid());
    }
}

void Invalid() {
    const DockTarget none;
    CheckTarget(!none.Valid() && !none.Matches({}) && !none.Same(none));
    CheckTarget(!none.LoadIcon() && !none.Launch(nullptr));
    for (auto bad : {L"App.exe", L"C:relative.exe", L"\\rooted.exe", L"\\\\server\\share\\App.exe",
                     L"\\\\?\\D:\\example.exe", L"\\\\.\\C:\\example.exe", L"https://example.invalid/App.exe",
                     L"shell:AppsFolder\\App.exe", L"file:///C:/App.exe", L"%LOCALAPPDATA%\\App.exe",
                     L"C:\\A.lnk", L"C:\\App.exe --arg", L"\"C:\\App.exe\"", L"C:\\A.exe:other.exe",
                     L"C:\\x\\..\\App.exe", L"C:\\.\\App.exe", L"C:\\x\\\\App.exe", L"C:\\x.\\App.exe",
                     L"C:\\x \\App.exe", L"C:\\.exe", L"C:\\COM1.exe", L"C:\\AUX\\App.exe", L"C:\\nul .exe",
                     L"C:\\A\tB.exe", L"C:\\A\nB.exe", L"C:\\a\u202eb.exe", L"C:\\A|B.exe", L"C:\\A*.exe"}) {
        DockTarget invalid{bad,{},L"示例"};
        CheckTarget(!invalid.Valid() && !invalid.Same(invalid));
    }
    const auto hidden = std::wstring(L"C:\\Test.exe") + wchar_t{} + L".exe";
    CheckTarget(!DockTarget{hidden,{},L"示例"}.Valid());
    CheckTarget(!DockTarget{L"C:\\" + std::wstring(2048,L'x') + L".exe",{},L"示例"}.Valid());
    CheckTarget(!DockTarget{L"C:\\Test.exe",std::wstring(257,L'x'),L"示例"}.Valid());
    CheckTarget(!DockTarget{L"C:\\Test.exe",{},std::wstring(151,L'x')}.Valid());
    CheckTarget(!DockTarget{L"C:\\Test.exe",{},L"注入\t字段"}.Valid());
}

void OwnedIcons() {
    // 只读系统自带资源，永不调用真实应用的启动入口。
    wchar_t folder[MAX_PATH]{};
    const auto length = GetWindowsDirectoryW(folder,MAX_PATH);
    CheckTarget(length && length < MAX_PATH);
    const DockTarget explorer{std::wstring(folder) + L"\\explorer.exe",{},L"资源管理器"};
    const HICON first = explorer.LoadIcon(), second = explorer.LoadIcon();
    CheckTarget(first && second && first != second);
    CheckTarget(DestroyIcon(first) != FALSE);
    ICONINFO info{};
    CheckTarget(GetIconInfo(second,&info) && info.fIcon);
    if (info.hbmColor) DeleteObject(info.hbmColor);
    if (info.hbmMask) DeleteObject(info.hbmMask);
    CheckTarget(DestroyIcon(second) != FALSE);
}
} // namespace

void TestDockTargets() {
    Classic();
    Packaged();
    Invalid();
    OwnedIcons();
}
