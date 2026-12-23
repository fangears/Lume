// 独立测试目标。只在这个编译单元里用三桌面数据替代系统查询，所有激活、移动和还原
// 请求均由本地函数记录。测试既不创建真实窗口，也不依赖使用者有几个虚拟桌面。
#include "Services/WindowService.h"
#include "Services/SettingsWatch.h"
#include <appmodel.h>
#include <dwmapi.h>
#include <shobjidl.h>
#include <oleacc.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <source_location>
#include <string_view>

namespace lume {
namespace {

constexpr GUID sampleIds[]{{111},{222},{333},{444}};
GUID desktopOrder[]{sampleIds[0],sampleIds[1],sampleIds[2]};
int activeDesktop{};
int reads{}, focused{}, restored{}, forbidden{}, requests{};
bool allowed = true, available = true;
DWORD showFailure{};
bool rejectCommand{},replaceOnFailure{};
int commands{},recipient{};
WPARAM lastCommand{};

struct Sample {
    int desk{};
    DWORD cloak{};
    bool minimized{}, pinned{}, visible{true}, enabled{true}, failed{};
    DWORD pid{0xff001234};
    LONG_PTR style{WS_OVERLAPPEDWINDOW}, extra{};
    const wchar_t* name{L"Sample"};
    int owner{}, popup{}, child{};
    const wchar_t* title{L"测试"};
    DWORD thread{1};
};

std::array<Sample,19> samples{{
    {.visible=false}, // 0 对应空句柄。
    {}, // 1 当前桌面前台窗口。
    {.desk=1, .cloak=DWM_CLOAKED_SHELL},
    {.desk=2, .minimized=true}, // 3 最小化后系统不一定继续遮蔽。
    {.desk=1, .cloak=DWM_CLOAKED_SHELL, .minimized=true},
    {.desk=2, .pinned=true}, // 5 固定到所有桌面。
    {.desk=1, .cloak=DWM_CLOAKED_APP},
    {.desk=3, .cloak=DWM_CLOAKED_SHELL}, // 7 归属已删除的桌面。
    {.cloak=DWM_CLOAKED_SHELL},
    {.cloak=DWM_CLOAKED_SHELL, .minimized=true},
    {.desk=1, .cloak=DWM_CLOAKED_SHELL, .failed=true},
    {.desk=2, .cloak=DWM_CLOAKED_SHELL, .style=WS_POPUP, .extra=WS_EX_NOREDIRECTIONBITMAP,
     .name=L"Windows.UI.Core.CoreWindow"},
    {.desk=1, .cloak=DWM_CLOAKED_SHELL, .name=L"ApplicationFrameWindow"}, // 12 空宿主。
    {.desk=1, .cloak=DWM_CLOAKED_SHELL, .name=L"ApplicationFrameWindow", .child=14},
    {.visible=false, .pid=91, .name=L"Windows.UI.Core.CoreWindow"},
    {.desk=1, .cloak=DWM_CLOAKED_SHELL, .extra=WS_EX_TOOLWINDOW},
    {.desk=2, .cloak=DWM_CLOAKED_SHELL, .extra=WS_EX_NOACTIVATE},
    {.desk=1, .cloak=DWM_CLOAKED_SHELL, .enabled=false, .popup=18},
    {.desk=1, .cloak=DWM_CLOAKED_SHELL, .owner=17}
}};

HWND Handle(int n) { return reinterpret_cast<HWND>(static_cast<UINT_PTR>(n)); }
int Number(HWND h) { return static_cast<int>(reinterpret_cast<UINT_PTR>(h)); }
Sample& Data(HWND h) { return samples.at(static_cast<size_t>(Number(h))); }

class Manager final : public IVirtualDesktopManager {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID,void** object) override { *object=this; return S_OK; }
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE IsWindowOnCurrentVirtualDesktop(HWND h,BOOL* here) override {
        const auto& sample=Data(h);
        *here=sample.desk==activeDesktop || sample.pinned;
        return sample.failed ? E_FAIL : S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetWindowDesktopId(HWND h,GUID* id) override {
        *id=sampleIds[Data(h).desk];
        return Data(h).failed ? E_FAIL : S_OK;
    }
    HRESULT STDMETHODCALLTYPE MoveWindowToDesktop(HWND,REFGUID) override { ++forbidden; return E_FAIL; }
} sampleManager;

// 通过局部名称解析替代系统入口，无需在正式代码中增加测试分支。
constexpr auto CoCreateInstance=[](REFCLSID cls,LPUNKNOWN,DWORD,REFIID,LPVOID* result) {
    if (!available || cls!=CLSID_VirtualDesktopManager) return E_FAIL;
    *result=static_cast<IVirtualDesktopManager*>(&sampleManager);
    return S_OK;
};
constexpr auto RegGetValueW=[](HKEY,LPCWSTR,LPCWSTR value,DWORD,LPDWORD,void* dest,LPDWORD size) -> LSTATUS {
    ++reads;
    const bool all=!wcscmp(value,L"VirtualDesktopIDs");
    if (!all && wcscmp(value,L"CurrentVirtualDesktop")) return ERROR_FILE_NOT_FOUND;
    const auto bytes=static_cast<DWORD>(all ? sizeof(desktopOrder) : sizeof(GUID));
    if (dest && *size<bytes) return ERROR_MORE_DATA;
    if (dest) std::memcpy(dest,all ? desktopOrder : &sampleIds[activeDesktop],bytes);
    *size=bytes;
    return ERROR_SUCCESS;
};
constexpr auto EnumWindows=[](WNDENUMPROC visit,LPARAM context) {
    for (int i=1; i<static_cast<int>(samples.size()); ++i) visit(Handle(i),context);
    return TRUE;
};
constexpr auto EnumChildWindows=[](HWND h,WNDENUMPROC visit,LPARAM context) {
    if (auto child=Data(h).child) visit(Handle(child),context);
    return TRUE;
};
constexpr auto GetWindowThreadProcessId=[](HWND h,LPDWORD pid) { *pid=Data(h).pid; return Data(h).thread; };
constexpr auto GetClassNameW=[](HWND h,LPWSTR text,int n) { return !wcscpy_s(text,n,Data(h).name); };
constexpr auto GetWindowTextW=[](HWND h,LPWSTR text,int n) {
    return wcscpy_s(text,n,Data(h).title)?0:int(wcslen(text));
};
constexpr auto DwmGetWindowAttribute=[](HWND h,DWORD field,void* out,DWORD) {
    if (field!=DWMWA_CLOAKED) return E_FAIL;
    *static_cast<DWORD*>(out)=Data(h).cloak;
    return S_OK;
};
constexpr auto GetForegroundWindow=[] { return Handle(1); };
constexpr auto GetAncestor=[](HWND h,UINT level) {
    return level==GA_ROOTOWNER && Data(h).owner ? Handle(Data(h).owner) : h;
};
constexpr auto GetWindow=[](HWND h,UINT) { return Handle(Data(h).owner); };
constexpr auto GetWindowLongPtrW=[](HWND h,int slot) {
    return slot==GWL_EXSTYLE ? Data(h).extra : Data(h).style;
};
constexpr auto IsWindowVisible=[](HWND h) { return Data(h).visible; };
constexpr auto IsWindowEnabled=[](HWND h) { return Data(h).enabled; };
constexpr auto IsIconic=[](HWND h) { return Data(h).minimized; };
constexpr auto GetLastActivePopup=[](HWND h) { return Handle(Data(h).popup); };
constexpr auto MonitorFromWindow=[](HWND,DWORD) { return reinterpret_cast<HMONITOR>(UINT_PTR{123}); };
int childReads{};
constexpr auto OpenProcess=[](DWORD,BOOL,DWORD pid) -> HANDLE {
    if (pid==samples[14].pid) ++childReads;
    return nullptr;
};
constexpr auto GetClassLongPtrW=[](HWND,int) { return ULONG_PTR{}; };
constexpr auto SetForegroundWindow=[](HWND h) { ++requests; focused=Number(h); return allowed; };
constexpr auto ShowWindowAsync=[](HWND h,int command) {
    if (showFailure) {
        if (replaceOnFailure) ++Data(h).thread;
        SetLastError(showFailure);
        return FALSE;
    }
    if (command==SW_RESTORE) restored=Number(h);
    else ++forbidden;
    return TRUE;
};
constexpr auto PostMessageW=[](HWND h,UINT msg,WPARAM w,LPARAM l) {
    if (msg!=WM_SYSCOMMAND || l || (w!=SC_RESTORE && w!=SC_MINIMIZE)) ++forbidden;
    ++commands;
    recipient=Number(h);
    lastCommand=w;
    return !rejectCommand;
};
constexpr auto SetWindowPos=[](HWND,HWND,int,int,int,int,UINT) { ++forbidden; return FALSE; };

void Check(bool ok,std::source_location at=std::source_location::current()) {
    if (ok) return;
    std::fprintf(stderr,"虚拟桌面隔离测试失败，第 %u 行。\n",at.line());
    std::abort();
}
} // namespace
} // namespace lume

#include "Services/WindowService.cpp"

int main() {
    using namespace lume;
    // 模态弹窗只会暂时禁用主窗口，不能让它从台前消失。
    {
        WindowService dialogs;
        const auto saved=samples[1];
        auto& window=samples[1];
        window.enabled=false;
        window.style|=WS_DISABLED;
        window.popup=5;
        Check(dialogs.Snapshot().front().stageEligible);
        window=saved;
        window.name=L"#32770";
        const auto dialog=dialogs.Snapshot().front();
        Check(dialog.dialog && !dialog.stageEligible);
        for (auto name:{L"CabinetWClass",L"ExploreWClass",L"OperationStatusWindow"}) {
            window.name=name;
            const auto app=dialogs.Snapshot().front();
            Check(!app.dialog && app.stageEligible);
        }
        window=saved;
        window.style&=~WS_MINIMIZEBOX;
        Check(!dialogs.Snapshot().front().stageEligible);
        window=saved;
    }
    WindowService service;
    std::vector<WindowItem> others;
    const auto first=service.Snapshot();
    Check(first.size()==3 && !reads);
    const auto here=service.Snapshot(&others);
    Check(here==first && here[1].handle==Handle(5) && others.size()==5 && reads==3);
    Check(others[0].handle==Handle(2) && others[0].desktopIndex==2 &&
          others[0].desktopId==sampleIds[1] && !others[0].isActive);
    Check(others[1].handle==Handle(3) && others[1].desktopIndex==3 && others[1].isMinimized);
    Check(others[2].handle==Handle(4) && others[2].isMinimized && others[3].handle==Handle(13));
    const auto saved=others;
    service.Snapshot(&others);
    Check(saved==others && !requests && !restored);

    // 本桌面的普通操作不能触及额外列表。跨桌面激活只能聚焦选中项或它自己的模态框。
    Check(!service.Activate(Handle(2)));
    service.Minimize(Handle(2));
    Check(!forbidden && !requests);
    Check(service.ActivateOther(others[0]) && focused==2 && !restored);
    Check(service.ActivateOther(others[1]) && focused==3 && restored==3);
    Check(service.ActivateOther(others[4]) && focused==18 && requests==3);
    focused=restored=0;
    samples[18].pid=123;
    Check(!service.ActivateOther(others[4]));

    // 分别模拟失效快照、句柄复用、窗口关闭、被移走、被固定、桌面切换及重排。
    auto item=others[0];
    ++item.processId;
    Check(!service.ActivateOther(item));
    item=others[0];
    item.desktopId=sampleIds[2];
    Check(!service.ActivateOther(item));
    item=others[0];
    item.desktopIndex=3;
    Check(!service.ActivateOther(item));
    item=others[0];
    ++samples[2].pid;
    Check(!service.ActivateOther(item));
    --samples[2].pid;
    ++samples[2].thread;
    Check(!service.ActivateOther(item));
    --samples[2].thread;
    samples[2].visible=false;
    Check(!service.ActivateOther(item));
    samples[2].visible=true;
    samples[2].desk=2;
    Check(!service.ActivateOther(item));
    samples[2].desk=1;
    samples[2].pinned=true;
    Check(!service.ActivateOther(item));
    samples[2].pinned=false;
    activeDesktop=1;
    Check(!service.ActivateOther(item));
    activeDesktop=0;
    std::swap(desktopOrder[1],desktopOrder[2]);
    Check(!service.ActivateOther(item));
    std::swap(desktopOrder[1],desktopOrder[2]);
    Check(!focused && !restored && !forbidden && requests==3);

    // 系统拒绝前台请求时不循环重试。默认快照丢弃异桌面授权。
    allowed=false;
    Check(!service.ActivateOther(item) && focused==2 && requests==4);
    focused=0;
    // 桌面切换后同一窗口改到当前列表，图标继续复用，旧的跨桌面点击失效。
    activeDesktop=1;
    samples[2].cloak=0;
    const auto next=service.Snapshot(&others);
    const auto activated=std::ranges::find(next,item.handle,&WindowItem::handle);
    Check(activated!=next.end() && activated->icon==item.icon && !activated->desktopIndex);
    Check(!service.ActivateOther(item) && !focused);
    activeDesktop=0;
    samples[2].cloak=DWM_CLOAKED_SHELL;
    service.Snapshot(&others);
    Check(std::ranges::find(others,item.handle,&WindowItem::handle)!=others.end());
    service.Snapshot();
    Check(!service.ActivateOther(item) && !focused);
    // 宿主先显示而应用子窗口延后创建。应用到达后只更新一次身份和图标，
    // 旧快照仍持有自己的图标，不能让宿主图标永久占用卡片。
    WindowService hosted;
    samples[1].name=L"ApplicationFrameWindow";
    const auto count=childReads;
    const auto emptyFrame=hosted.Snapshot();
    Check(hosted.Snapshot()==emptyFrame && childReads==count);
    samples[1].child=14;
    const auto childReady=hosted.Snapshot();
    Check(childReads==count+1 && childReady.front().icon!=emptyFrame.front().icon);
    Check(hosted.Snapshot()==childReady && childReads==count+1);
    samples[1].child=0;
    // 两扇文件夹共享进程。切换时标题交替清空，入口和各自的最后有效标题必须独立。
    WindowService folders;
    samples[1].name=samples[5].name=L"CabinetWClass";
    samples[1].title=L"项目";
    samples[5].title=L"图片";
    const auto before=folders.Snapshot();
    for (int i=0;i<50;++i) {
        samples[1].title=i%2?L"项目":L"";
        samples[5].title=i%2?L"":L"图片";
        Check(folders.Snapshot()==before);
    }
    samples[5].visible=false;
    Check(folders.Snapshot().size()+1==before.size());
    samples[5].visible=true;
    const auto reopened=folders.Snapshot();
    Check(reopened.size()==before.size() && reopened[1].title==L"文件资源管理器");
    // 窗口从缓存移除、复用句柄后，旧模型在替换前仍可安全绘制原图标。
    Check(before[1].icon && before[1].iconOwner.get()==before[1].icon && before[1].icon!=reopened[1].icon);
    const auto copy=CopyIcon(before[1].icon);
    Check(copy!=nullptr);
    DestroyIcon(copy);
    samples[5].name=L"Sample";
    Check(folders.Snapshot().size()+1==before.size());
    samples[5].name=L"CabinetWClass";
    samples[5].extra=WS_EX_TOOLWINDOW;
    Check(folders.Snapshot().size()+1==before.size());
    // 浏览器同进程多窗。标题只用于展示，短暂空标题不会换掉预览或丢失原窗口。
    WindowService browsers;
    samples[1].name=samples[5].name=L"Chrome_WidgetWin_1";
    samples[1].title=L"页面一";
    samples[5].title=L"页面二";
    samples[5].extra=0;
    const auto pages=browsers.Snapshot();
    Check(pages.size()==before.size());
    for (int i=0;i<50;++i) {
        samples[1].title=i%2?L"页面一":L"";
        samples[5].title=i%2?L"":L"页面二";
        Check(browsers.Snapshot()==pages);
    }
    // 工具窗口、另一个线程复用的句柄、新出现的无标题窗口都不能继承旧页面。
    ++samples[5].thread;
    Check(browsers.Snapshot().size()+1==pages.size());
    --samples[5].thread;
    Check(browsers.Snapshot().size()+1==pages.size());
    samples[5].title=L"页面三";
    Check(browsers.Snapshot()[1].title==L"页面三");
    samples[5].title=L"";
    samples[5].extra=WS_EX_TOOLWINDOW;
    Check(browsers.Snapshot().size()+1==pages.size());
    available=false;
    WindowService noManager;
    noManager.Snapshot(&others);
    Check(others.empty() && !noManager.ActivateOther(item) && !forbidden && requests==4);
    // 普通权限进程控制以管理员身份打开的可见主窗口。原调用被系统拒绝时，
    // 只给用户选中的窗口投递一次系统命令，不能把激活最小化窗口算作还原。
    available=allowed=true;
    WindowService protectedWindows;
    auto& elevated=samples[1];
    elevated.name=L"Avalonia-sample";
    elevated.extra=WS_EX_APPWINDOW|WS_EX_NOREDIRECTIONBITMAP|WS_EX_WINDOWEDGE;
    elevated.title=L"测试主窗口";
    elevated.minimized=true;
    const auto local=protectedWindows.Snapshot(&others);
    Check(local.front().handle==Handle(1) && local.front().isMinimized && !commands);
    showFailure=ERROR_ACCESS_DENIED;
    Check(protectedWindows.Activate(Handle(1)) && commands==1 && recipient==1 &&
          lastCommand==SC_RESTORE && requests==5);
    elevated.minimized=false;
    protectedWindows.Minimize(Handle(1));
    Check(commands==2 && recipient==1 && lastCommand==SC_MINIMIZE);
    protectedWindows.Minimize(Handle(2));
    Check(!protectedWindows.Activate(Handle(3)) && commands==2);
    elevated.minimized=true;
    rejectCommand=true;
    Check(!protectedWindows.Activate(Handle(1)) && commands==3 && requests==5);
    rejectCommand=false;
    showFailure=ERROR_INVALID_WINDOW_HANDLE;
    Check(!protectedWindows.Activate(Handle(1)) && commands==3 && requests==5);
    showFailure=ERROR_ACCESS_DENIED;
    elevated.enabled=false;
    Check(!protectedWindows.Activate(Handle(1)) && commands==3);
    elevated.enabled=true;
    replaceOnFailure=true;
    Check(!protectedWindows.Activate(Handle(1)) && commands==3 && requests==5 && !forbidden);
    std::puts("虚拟桌面隔离测试通过。");
}
