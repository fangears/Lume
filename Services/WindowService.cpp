#include "WindowService.h"
#include "WindowCommand.h"
#include "StageManager.h"
#include "SettingsWatch.h"
#include "WindowIcon.h"

#include <appmodel.h>
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <shlobj.h>
#include <shellapi.h>
#include <propsys.h>
#include <propkey.h>
#include <shobjidl.h>
#include <oleacc.h>
#include <wrl/client.h>
#include <algorithm>
#include <cwchar>
#include <iterator>
#include <string_view>

#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "version.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")

namespace lume {

VirtualDesktopInfo VirtualDesktopInfo::FromIds(std::span<const GUID> ids, const GUID& current) {
    if (ids.empty() || ids.size() > 4096 || std::ranges::find(ids, GUID{}) != ids.end()) return {};
    const GUID id = current == GUID{} && ids.size() == 1 ? ids.front() : current;
    const auto it = std::ranges::find(ids, id);
    // 切换或删除桌面时，两次系统写入可能尚未同步。只接受唯一可确认的序号。
    if (it == ids.end() || std::find(it+1,ids.end(),id) != ids.end()) return {};
    return {id, static_cast<int>(it - ids.begin()) + 1, static_cast<int>(ids.size()), {}};
}

std::wstring VirtualDesktopInfo::Label() const {
    if (index <= 0 || index > count) return L"当前桌面";
    return (name.empty() ? L"桌面" : name) + L" " + std::to_wstring(index) +
           L" / " + std::to_wstring(count);
}

std::optional<RECT> RecoveryRect(const RECT& window, const RECT& work, int dpi) {
    if (IsRectEmpty(&window) || IsRectEmpty(&work)) return {};
    const int scale = dpi > 0 ? dpi : 96;
    const LONG width = std::min(window.right-window.left, work.right-work.left);
    const LONG height = std::min(window.bottom-window.top, work.bottom-work.top);
    // 留出可拖动的标题区，按显示器缩放换算像素。允许贴边窗口的透明边框越过屏幕。
    RECT title = window, visible{};
    title.bottom = title.top + std::min(static_cast<LONG>(MulDiv(40, scale, 96)), height);
    if (IntersectRect(&visible, &title, &work) &&
        visible.right-visible.left >= std::min(static_cast<LONG>(MulDiv(96, scale, 96)), width) &&
        visible.bottom-visible.top >= std::min(static_cast<LONG>(MulDiv(16, scale, 96)), height)) return {};
    const LONG x = work.left + (work.right-work.left-width)/2;
    const LONG y = work.top + (work.bottom-work.top-height)/2;
    return RECT{x,y,x+width,y+height};
}

namespace {

constexpr wchar_t desktopKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VirtualDesktops";

// 旧版系统将当前桌面保存在登录会话下，而顺序、名称仍在公共位置。
std::wstring SessionKey() {
    DWORD session{};
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &session)) return {};
    return L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\SessionInfo\\" +
           std::to_wstring(session) + L"\\VirtualDesktops";
}

GUID ReadCurrentId(const wchar_t* key) {
    GUID id{};
    DWORD bytes = sizeof(id);
    if (*key && RegGetValueW(HKEY_CURRENT_USER, key, L"CurrentVirtualDesktop",
                             RRF_RT_REG_BINARY, nullptr, &id, &bytes) == ERROR_SUCCESS &&
        bytes == sizeof(id)) return id;
    return {};
}

struct DesktopOrder {
    std::vector<GUID> ids;
    VirtualDesktopInfo current;

    int OtherIndex(const GUID& id) const {
        if (!current.index || id == GUID{} || id == current.id) return 0;
        return VirtualDesktopInfo::FromIds(ids,id).index;
    }
};

DesktopOrder ReadOrder() {
    DWORD bytes{};
    auto read = [&](GUID* ids) {
        return RegGetValueW(HKEY_CURRENT_USER, desktopKey, L"VirtualDesktopIDs",
                            RRF_RT_REG_BINARY, nullptr, ids, &bytes) == ERROR_SUCCESS;
    };
    if (!read(nullptr) || !bytes || bytes % sizeof(GUID) || bytes > 4096 * sizeof(GUID)) return {};
    DesktopOrder order;
    order.ids.resize(bytes / sizeof(GUID));
    if (!read(order.ids.data()) || bytes % sizeof(GUID)) return {};
    order.ids.resize(bytes / sizeof(GUID));
    order.current = VirtualDesktopInfo::FromIds(order.ids, ReadCurrentId(desktopKey));
    if (!order.current.index)
        order.current = VirtualDesktopInfo::FromIds(order.ids, ReadCurrentId(SessionKey().c_str()));
    return order;
}

int MonitorDpi(HMONITOR screen) {
    UINT x=96,y=96;
    if (screen && SUCCEEDED(GetDpiForMonitor(screen,MDT_EFFECTIVE_DPI,&x,&y)) && x) return static_cast<int>(x);
    return 96;
}

BOOL CALLBACK CheckTitle(HMONITOR monitor, HDC, LPRECT, LPARAM data) {
    MONITORINFO info{sizeof(info)};
    const auto& bounds = *reinterpret_cast<const RECT*>(data);
    // 只要任一屏幕能操作标题栏，就保留原位置。
    return GetMonitorInfoW(monitor, &info) && RecoveryRect(bounds, info.rcWork, MonitorDpi(monitor)).has_value();
}

std::optional<RECT> Destination(HWND handle) {
    RECT bounds{};
    if (IsIconic(handle) || !GetWindowRect(handle, &bounds) || IsRectEmpty(&bounds)) return {};
    const auto screen = MonitorFromRect(&bounds, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(screen, &info)) return {};
    const int dpi = MonitorDpi(screen);
    auto target = RecoveryRect(bounds, info.rcWork, dpi);
    if (!target) return {};
    RECT visible{};
    if (FAILED(DwmGetWindowAttribute(handle, DWMWA_EXTENDED_FRAME_BOUNDS, &visible, sizeof(visible))) ||
        IsRectEmpty(&visible)) visible = bounds;
    // 全屏、含隐形阴影的无边框全屏及经台前调度侧边让位的无边框全屏窗不回缩到工作区。
    const bool fullHeight = visible.top <= info.rcMonitor.top && visible.bottom >= info.rcMonitor.bottom &&
                            visible.left >= info.rcMonitor.left && visible.right <= info.rcMonitor.right &&
                            (visible.right - visible.left) * 2 >= (info.rcMonitor.right - info.rcMonitor.left);
    if ((IsZoomed(handle) && MonitorFromRect(&bounds, MONITOR_DEFAULTTONULL)) ||
        EqualRect(&bounds, &info.rcMonitor) ||
        (visible.left <= info.rcMonitor.left && visible.top <= info.rcMonitor.top &&
         visible.right >= info.rcMonitor.right && visible.bottom >= info.rcMonitor.bottom) ||
        fullHeight) return {};
    if (!EnumDisplayMonitors(nullptr, &bounds, CheckTitle, reinterpret_cast<LPARAM>(&bounds))) return {};
    return target;
}

DWORD ProcessId(HWND window) {
    DWORD pid{};
    GetWindowThreadProcessId(window, &pid);
    return pid;
}

// 只有系统明确判定为异桌面且提供了归属标识，才写入 other。被应用自己隐藏的窗口排除。
bool OnDesktop(IVirtualDesktopManager* manager, HWND window, GUID* other = nullptr) {
    if (other) *other = {};
    DWORD cloaked{};
    DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    if (cloaked && cloaked != DWM_CLOAKED_SHELL) return false;
    const bool hidden = cloaked && !IsIconic(window);
    if (hidden && !other) return false;
    // 最小化的异桌面窗口不一定被系统隐藏。以系统的成员判断为准，
    // 不比较两个桌面编号，避免漏掉固定在所有桌面上的窗口。
    BOOL current{};
    if (!manager || manager->IsWindowOnCurrentVirtualDesktop(window, &current) != S_OK)
        return !cloaked;
    if (!current) {
        GUID id{};
        if (other && manager->GetWindowDesktopId(window, &id) == S_OK) *other = id;
        return false;
    }
    if (!cloaked) return true;
    if (hidden) return false;
    // 系统已确认该最小化窗口在当前桌面；固定在全部桌面上的最小化 UWP 窗口可能返回空 GUID。
    return true;
}

bool DesktopClass(std::wstring_view name) {
    return name == L"Progman" || name == L"WorkerW";
}

bool ShellClass(std::wstring_view name) {
    return DesktopClass(name) || name == L"Shell_TrayWnd" ||
           name == L"Shell_SecondaryTrayWnd" || name == L"DV2ControlHost";
}

bool FolderClass(std::wstring_view name) {
    return name==L"CabinetWClass" || name==L"ExploreWClass";
}

std::wstring ImagePath(DWORD pid, std::wstring& appId) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return {};
    wchar_t path[2049];
    DWORD length = static_cast<DWORD>(std::size(path));
    const BOOL ok = QueryFullProcessImageNameW(process, 0, path, &length);
    // 桌面程序也可自行指定分组名，只有系统确认归属这个包的标识才可用于重新激活。
    wchar_t family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1], id[APPLICATION_USER_MODEL_ID_MAX_LENGTH + 1];
    UINT32 familySize = static_cast<UINT32>(std::size(family)), idSize = static_cast<UINT32>(std::size(id));
    const bool packaged = GetPackageFamilyName(process, &familySize, family) == ERROR_SUCCESS &&
        GetApplicationUserModelId(process, &idSize, id) == ERROR_SUCCESS;
    CloseHandle(process);
    if (packaged && familySize > 1 && idSize > familySize + 1 && id[familySize-1] == L'!' &&
        !_wcsnicmp(family, id, familySize-1)) appId.assign(id, idSize-1);
    return ok ? std::wstring(path, length) : std::wstring{};
}

// 部分商店应用的顶层窗口由系统代理，真正的应用在子窗口中。
BOOL CALLBACK FindHostedApp(HWND child, LPARAM data) {
    wchar_t name[64];
    if (GetClassNameW(child, name, static_cast<int>(std::size(name))) &&
        std::wstring_view(name) == L"Windows.UI.Core.CoreWindow") {
        auto& app=*reinterpret_cast<DWORD*>(data);
        const auto pid=ProcessId(child);
        if (pid && pid!=app) {
            app=pid;
            return FALSE;
        }
    }
    return TRUE;
}

bool OtherAppWindow(HWND window, std::wstring_view name, DWORD pid) {
    // 系统会暂存已关闭界面的无边框子视图及空宿主。它们与异桌面窗口一样可能被外壳隐藏。
    if (IsIconic(window)) return true;
    if (name == L"Windows.UI.Core.CoreWindow") {
        const auto style = GetWindowLongPtrW(window,GWL_STYLE);
        const auto ex = GetWindowLongPtrW(window,GWL_EXSTYLE);
        return !(style & WS_POPUP) || (style & WS_CAPTION) || (ex & WS_EX_APPWINDOW) ||
               !(ex & WS_EX_NOREDIRECTIONBITMAP);
    }
    if (name != L"ApplicationFrameWindow") return true;
    DWORD child=pid;
    EnumChildWindows(window,FindHostedApp,reinterpret_cast<LPARAM>(&child));
    return child && child != pid;
}

bool LocalImage(const std::wstring& path) {
    if (path.size() < 3 || path[1] != L':') return false;
    const wchar_t root[] = {path[0], L':', L'\\', 0};
    return GetDriveTypeW(root) == DRIVE_FIXED;
}

std::wstring Description(const wchar_t* path) {
    DWORD unused{};
    const DWORD size = GetFileVersionInfoSizeW(path, &unused);
    if (!size || size > 1024 * 1024) return {};
    std::vector<BYTE> data(size);
    if (!GetFileVersionInfoW(path, 0, size, data.data())) return {};
    struct Translation { WORD language, page; };
    void* table{};
    UINT length{};
    if (!VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", &table, &length) ||
        length < sizeof(Translation)) return {};
    const auto& lang = *static_cast<Translation*>(table);
    wchar_t query[64];
    swprintf_s(query, L"\\StringFileInfo\\%04x%04x\\FileDescription", lang.language, lang.page);
    void* text{};
    if (VerQueryValueW(data.data(), query, &text, &length) && length > 1) {
        const auto* chars = static_cast<const wchar_t*>(text);
        return std::wstring(chars, wcsnlen(chars, length));
    }
    return {};
}

HICON ReadIcon(HWND window, const std::wstring& path, bool local) {
    // 不向应用发送同步消息，即使目标无响应也不会拖住桌面。
    const auto shared = reinterpret_cast<HICON>(GetClassLongPtrW(window, GCLP_HICON));
    // 程序坞悬停时会放大，优先从本地应用取一次高分辨率图标。
    HICON icon{};
    if (local && PrivateExtractIconsW(path.c_str(), 0, 96, 96, &icon, nullptr, 1, 0) == 1 && icon)
        return icon;
    if (shared) {
        if (HICON copy = CopyIcon(shared)) return copy;
    }
    return nullptr;
}

bool BrowserClass(std::wstring_view name) {return name==L"Chrome_WidgetWin_1";}
} // namespace

struct WindowService::Enumeration {
    HWND active;
    IVirtualDesktopManager* manager;
    std::vector<WindowItem> items;
    std::vector<WindowItem>* others;
    std::optional<DesktopOrder> order;
    const decltype(cache_)& previous;
    static BOOL CALLBACK Collect(HWND,LPARAM);
};

BOOL CALLBACK WindowService::Enumeration::Collect(HWND window, LPARAM data) {
    if (!IsWindowVisible(window)) return TRUE;
    const LONG_PTR style = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if (style & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT)) return TRUE;
    if (style & WS_EX_LAYERED) {
        BYTE alpha = 255;
        DWORD flags{};
        if (GetLayeredWindowAttributes(window, nullptr, &alpha, &flags) && (flags & LWA_ALPHA) && alpha == 0)
            return TRUE;
    }
    const bool owned=GetWindow(window,GW_OWNER)!=nullptr;
    if (!(style & WS_EX_APPWINDOW) && owned) return TRUE;
    DWORD pid{};
    const auto thread=GetWindowThreadProcessId(window,&pid);
    const bool own=pid==GetCurrentProcessId();
    if (!pid || (own && !IsSettingsWindow(window))) return TRUE;

    auto& state = *reinterpret_cast<Enumeration*>(data);
    wchar_t title[1024]{}, name[128];
    if (!GetClassNameW(window,name,static_cast<int>(std::size(name))) || ShellClass(name)) return TRUE;
    const auto windowStyle=GetWindowLongPtrW(window,GWL_STYLE);
    // 文件夹切换目录、浏览器切换页面时标题可能暂时为空。浏览器只沿用上一份
    // 快照中同一扇可最小化的主窗口，不能把新出现的无标题辅助窗口加入侧栏。
    if (!GetWindowTextW(window,title,static_cast<int>(std::size(title)))) {
        if (!(windowStyle&WS_MINIMIZEBOX)) return TRUE;
        if (!FolderClass(name)) {
            if (!BrowserClass(name) || owned) return TRUE;
            const auto it=state.previous.find(window);
            if (it==state.previous.end() || it->second.processId!=pid ||
                it->second.threadId!=thread || it->second.lastTitle.empty()) return TRUE;
        }
    }

    GUID other{};
    int index{};
    if (!OnDesktop(state.manager, window, state.others ? &other : nullptr)) {
        if (!state.others || other == GUID{} || !OtherAppWindow(window,name,pid)) return TRUE;
        // 仅发现异桌面窗口时读取一次顺序，避免普通单桌面刷新访问注册表。
        if (!state.order) state.order = ReadOrder();
        index = state.order->OtherIndex(other);
        if (!index) return TRUE;
    }
    auto& item = (index ? *state.others : state.items).emplace_back();
    item.desktopId = other;
    item.desktopIndex = index;
    item.handle = window;
    item.isSettings = own;
    item.processId = pid;
    item.threadId = thread;
    item.title = title;
    item.stageEligible = !StageExclusion(windowStyle,style,owned,name);
    item.dialog = std::wstring_view(name)==L"#32770";
    item.isActive = !index && window == state.active;
    item.isMinimized = IsIconic(window) != FALSE;
    item.monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
    return TRUE;
}

struct WindowService::VirtualDesktops {
    Microsoft::WRL::ComPtr<IVirtualDesktopManager> manager;
    std::unique_ptr<SettingsWatch> main, session, sessionParent;
    HWND target{};
    UINT message{};
    void EnsureSession() {
        if (!target || !message || ReadCurrentId(desktopKey)!=GUID{}) return;
        if (session && session->Alive()) return;
        auto next=std::make_unique<SettingsWatch>();
        if (next->Start(SessionKey().c_str(),target,message)) {
            session=std::move(next);
            sessionParent.reset();
            return;
        }
        if (sessionParent && sessionParent->Alive()) return;
        DWORD sid{};
        if (!ProcessIdToSessionId(GetCurrentProcessId(),&sid)) return;
        const auto parent=L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\SessionInfo\\"+std::to_wstring(sid);
        auto fallback=std::make_unique<SettingsWatch>();
        if (fallback->Start(parent.c_str(),target,message) ||
            fallback->Start(L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\SessionInfo",target,message))
            sessionParent=std::move(fallback);
    }
};

WindowService::WindowService() : desktops_(std::make_unique<VirtualDesktops>()) {
    CoCreateInstance(CLSID_VirtualDesktopManager, nullptr, CLSCTX_INPROC_SERVER,
                     IID_PPV_ARGS(desktops_->manager.GetAddressOf()));
}

WindowService::~WindowService() = default;

bool WindowService::WatchIcons(HWND target,UINT message) {
    icons_.reset();
    for (auto& [window,entry]:cache_) entry.iconTicket=entry.lastIconCheck=0;
    if (!target) return !message;
    auto queue=std::make_unique<window_icon::Queue>();
    if (!queue->Start(target,message)) return false;
    icons_=std::move(queue);
    return true;
}

VirtualDesktopInfo WindowService::CurrentDesktop() const {
    if (desktops_) desktops_->EnsureSession();
    auto info = ReadOrder().current;
    if (!info.index) return {};

    wchar_t guid[39], name[256];
    if (!StringFromGUID2(info.id, guid, static_cast<int>(std::size(guid)))) return info;
    const auto key = std::wstring(desktopKey) + L"\\Desktops\\" + guid;
    DWORD bytes = sizeof(name);
    if (RegGetValueW(HKEY_CURRENT_USER, key.c_str(), L"Name", RRF_RT_REG_SZ,
                     nullptr, name, &bytes) == ERROR_SUCCESS && bytes >= sizeof(wchar_t))
        info.name = name;
    return info;
}

bool WindowService::WatchDesktops(HWND target, UINT message) {
    desktops_->main.reset();
    desktops_->session.reset();
    desktops_->sessionParent.reset();
    desktops_->target=target;
    desktops_->message=message;
    if (!target) return !message;
    if (!message || ProcessId(target) != GetCurrentProcessId()) return false;
    auto main = std::make_unique<SettingsWatch>();
    if (!main->Start(desktopKey, target, message)) return false;
    desktops_->main = std::move(main);
    desktops_->EnsureSession();
    return true;
}

bool WindowService::EnsureCurrentDesktop(HWND ownWindow, const VirtualDesktopInfo& desktop) {
    auto* manager = desktops_->manager.Get();
    if (!manager || !ownWindow || ProcessId(ownWindow) != GetCurrentProcessId() ||
        GetAncestor(ownWindow, GA_PARENT) != GetDesktopWindow())
        return false;
    BOOL current{};
    if (FAILED(manager->IsWindowOnCurrentVirtualDesktop(ownWindow, &current))) return false;
    if (current) return true;
    // 仅移动自己的顶层窗口，切换过程中拒绝已过期的目标。
    if (desktop.id == GUID{} || desktop.id != CurrentDesktop().id ||
        ProcessId(ownWindow) != GetCurrentProcessId()) return false;
    return SUCCEEDED(manager->MoveWindowToDesktop(ownWindow, desktop.id));
}

std::vector<WindowItem> WindowService::Snapshot(std::vector<WindowItem>* others) {
    if (others) others->clear();
    HWND active = GetForegroundWindow();
    if (active && !(GetWindowLongPtrW(active, GWL_EXSTYLE) & WS_EX_APPWINDOW))
        active = GetAncestor(active, GA_ROOTOWNER);
    Enumeration state{active, desktops_->manager.Get(), {}, others, {},cache_};
    state.items.reserve(cache_.size() + 4);
    EnumWindows(Enumeration::Collect, reinterpret_cast<LPARAM>(&state));

    std::vector<window_icon::Request> checks;
    const auto now=GetTickCount64();
    if (icons_) for (auto& result:icons_->Take()) {
        auto found=cache_.find(result.window);
        if (found==cache_.end()) continue;
        auto& entry=found->second;
        if (entry.processId!=result.pid || entry.iconTicket!=result.ticket) continue;
        entry.iconTicket=0;
        DWORD pid{};
        if (result.icon && GetWindowThreadProcessId(result.window,&pid)==result.thread && pid==result.pid) {
            entry.icon=std::move(result.icon);
            entry.genericIcon=false;
            entry.customIcon=result.source==window_icon::Source::Window || result.source==window_icon::Source::Taskbar;
            if (result.source==window_icon::Source::SettingsFrame) {
                entry.appId=window_icon::settingsPackage;
                entry.appName=L"设置";
            }
        }
    }
    for (auto& [handle, meta] : cache_) meta.seen = false;
    auto describe = [&](WindowItem& item) {
        auto it = cache_.find(item.handle);
        DWORD appPid=item.processId;
        if (it!=cache_.end()) {
            const bool same=it->second.processId==item.processId && it->second.threadId==item.threadId;
            // 宿主可能先于应用子窗口出现。应用就绪后连同旧图标请求编号一起丢弃宿主元数据。
            if (same && it->second.awaitHosted)
                EnumChildWindows(item.handle,FindHostedApp,reinterpret_cast<LPARAM>(&appPid));
            if (!same || (appPid && appPid!=item.processId)) cache_.erase(it);
        }
        auto& meta = cache_[item.handle];
        if (!meta.processId) {
            meta.processId = item.processId;
            meta.threadId = item.threadId;
            wchar_t name[64]{};
            GetClassNameW(item.handle, name, static_cast<int>(std::size(name)));
            if (FolderClass(name)) meta.lastTitle=L"文件资源管理器";
            if (BrowserClass(name)) meta.lastTitle=item.title;
            if (std::wstring_view(name)==L"ApplicationFrameWindow" && appPid==item.processId) {
                EnumChildWindows(item.handle, FindHostedApp, reinterpret_cast<LPARAM>(&appPid));
                meta.awaitHosted=!appPid || appPid==item.processId;
            }
            // 设置随窗口出现和消失。避免把常驻进程当作可固定、可重复启动的应用。
            if (item.isSettings) meta.appName=L"微光设置";
            else meta.exePath = ImagePath(appPid, meta.appId);
            // 最小化 UWP 窗口可能暂缺宿主子窗口，读取窗口任务栏包身份以免不同应用折叠成同一入口。
            if (meta.awaitHosted && meta.appId.empty()) {
                Microsoft::WRL::ComPtr<IPropertyStore> store;
                if (SUCCEEDED(SHGetPropertyStoreForWindow(item.handle,IID_PPV_ARGS(&store))) && store) {
                    PROPVARIANT value{};
                    if (SUCCEEDED(store->GetValue(PKEY_AppUserModel_ID,&value))) {
                        if (value.vt==VT_LPWSTR && value.pwszVal && *value.pwszVal) meta.appId=value.pwszVal;
                        PropVariantClear(&value);
                    }
                }
            }
            const bool local = LocalImage(meta.exePath);
            if (local) meta.appName = Description(meta.exePath.c_str());
            if (meta.appName.empty() && !meta.exePath.empty()) {
                meta.appName = meta.exePath.substr(meta.exePath.find_last_of(L"\\/") + 1);
                const auto dot = meta.appName.find_last_of(L'.');
                if (dot != std::wstring::npos) meta.appName.resize(dot);
            }
            // 有异步图标服务时先显示窗口类的现成图标，避免在刷新时逐一读取程序文件。
            if (!icons_ && !item.isSettings) meta.icon=window_icon::SystemSettings(meta.exePath,meta.appId);
            if (!meta.icon) {
                auto icon=ReadIcon(item.handle,meta.exePath,local && !icons_);
                meta.genericIcon=!icon;
                if (!icon) icon=CopyIcon(LoadIconW(nullptr,IDI_APPLICATION));
                if (icon) meta.icon.reset(icon,DestroyIcon);
            }
        }
        // 首次发现、进入最小化和重新聚焦时才复核，普通标题/位置通知不重复读盘。
        if (icons_ && !item.isSettings && !meta.iconTicket &&
            (!meta.lastIconCheck || (item.isMinimized && !meta.wasMinimized) ||
             (item.isActive && !meta.wasActive && now-meta.lastIconCheck>=3000))) {
            DWORD pid{};
            const auto thread=GetWindowThreadProcessId(item.handle,&pid);
            if (thread && pid==item.processId) {
                meta.iconTicket=++nextIconTicket_;
                checks.push_back({item.handle,pid,thread,meta.iconTicket,meta.exePath,meta.icon,
                                  !meta.lastIconCheck || meta.genericIcon || meta.customIcon,meta.appId});
                meta.lastIconCheck=now;
            }
        }
        if (!item.isMinimized) {
            RECT r{};
            if (GetWindowRect(item.handle,&r) && !IsRectEmpty(&r) && !IsIconic(item.handle))
                meta.lastSize={r.right-r.left,r.bottom-r.top};
        } else item.previewSize=meta.lastSize;
        meta.wasActive=item.isActive;
        meta.wasMinimized=item.isMinimized;
        if (!meta.lastTitle.empty()) {
            if (item.title.empty()) item.title=meta.lastTitle;
            else meta.lastTitle=item.title;
        }
        meta.seen = true;
        meta.desktopId = item.desktopId;
        item.appName = meta.appName.empty() ? item.title : meta.appName;
        item.exePath = meta.exePath;
        item.appId = meta.appId;
        item.iconOwner=meta.icon;
        item.icon=item.iconOwner.get();
        item.genericIcon=meta.genericIcon;
    };
    std::ranges::for_each(state.items, describe);
    if (others) std::ranges::for_each(*others, describe);
    std::erase_if(cache_, [](const auto& entry) { return !entry.second.seen; });
    if (!checks.empty()) icons_->Submit(std::move(checks));
    return std::move(state.items);
}

std::optional<WindowIdentity> WindowService::CurrentWindow(HWND handle) const {
    // 窗口可能在两次事件之间关闭，句柄也可能被其他进程复用。
    const auto it = cache_.find(handle);
    if (it==cache_.end() || it->second.desktopId!=GUID{}) return {};
    const WindowIdentity target{handle,it->second.processId,it->second.threadId};
    if ((target.process==GetCurrentProcessId() && !IsSettingsWindow(handle)) ||
        !IsWindowVisible(handle) || !OnDesktop(desktops_->manager.Get(),handle)) return {};
    DWORD pid{};
    if (GetWindowThreadProcessId(handle,&pid)!=target.thread || pid!=target.process) return {};
    return target;
}

static bool Reposition(HWND handle, const RECT& r) {
    return SetWindowPos(handle, nullptr, r.left, r.top, r.right-r.left, r.bottom-r.top,
                        SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_ASYNCWINDOWPOS) != FALSE;
}

bool WindowService::Recover(HWND handle) {
    if (!CurrentWindow(handle)) return false;
    const auto r = Destination(handle);
    return r && Reposition(handle, *r);
}

bool WindowService::Activate(HWND handle, bool toggle) {
    const auto target=CurrentWindow(handle);
    if (!target) return false;
    const bool restoring=IsIconic(handle)!=FALSE;
    if (restoring) {
        // 获得焦点不等于退出最小化。还原请求被拒时不能误报成功并丢掉收起记录。
        if (!RequestWindowShow(*target,SW_RESTORE)) return false;
    } else if (auto r = Destination(handle)) Reposition(handle, *r);
    else if (toggle && GetForegroundWindow() == handle && IsWindowEnabled(handle)) {
        return RequestWindowShow(*target,SW_MINIMIZE);
    }
    if (!IsWindowEnabled(handle)) {
        HWND popup = GetLastActivePopup(handle);
        if (popup && popup != handle && IsWindowVisible(popup) &&
            OnDesktop(desktops_->manager.Get(), popup)) {
            if (ProcessId(popup) == ProcessId(handle)) {
                if (auto r = Destination(popup)) Reposition(popup, *r);
            }
            handle = popup;
        }
    }
    return SetForegroundWindow(handle) != FALSE || restoring;
}

bool WindowService::ActivateOther(const WindowItem& item) {
    // 外壳查询期间可能处理新的窗口事件，先复制用户这次选中的身份。
    const HWND window = item.handle;
    const DWORD pid = item.processId;
    const DWORD thread=item.threadId;
    const GUID desktop = item.desktopId;
    const int index = item.desktopIndex;
    auto* manager = desktops_->manager.Get();
    if (!window || !pid || desktop == GUID{} || index <= 0 || !manager) return false;
    if (pid==GetCurrentProcessId() && (!item.isSettings || !IsSettingsWindow(window))) return false;
    const auto selected = [&] {
        const auto cached = cache_.find(window);
        DWORD actual{};
        return cached!=cache_.end() && cached->second.processId==pid && cached->second.desktopId==desktop &&
               cached->second.threadId==thread && GetWindowThreadProcessId(window,&actual)==thread && actual==pid;
    };
    if (!selected()) return false;

    const auto belongs = [&](HWND target) {
        GUID live{};
        return target && IsWindowVisible(target) && ProcessId(target) == pid &&
            !(GetWindowLongPtrW(target,GWL_EXSTYLE) & WS_EX_NOACTIVATE) &&
            !OnDesktop(manager, target, &live) && live == desktop;
    };
    wchar_t name[128]{};
    if (!belongs(window) || GetAncestor(window, GA_ROOT) != window ||
        !GetClassNameW(window,name,static_cast<int>(std::size(name))) || ShellClass(name) ||
        !OtherAppWindow(window,name,pid)) return false;
    const LONG_PTR style = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if ((style & WS_EX_TOOLWINDOW) || (!(style & WS_EX_APPWINDOW) && GetWindow(window, GW_OWNER))) return false;
    HWND focus = window;
    if (!IsWindowEnabled(window)) {
        focus = GetLastActivePopup(window);
        if (focus == window || !belongs(focus) || !IsWindowEnabled(focus) ||
            GetAncestor(focus,GA_ROOTOWNER) != GetAncestor(window,GA_ROOTOWNER)) return false;
    }
    if (!selected() || ReadOrder().OtherIndex(desktop) != index || ProcessId(window) != pid ||
        (focus != window && ProcessId(focus) != pid)) return false;
    // 让系统随前台窗口选择虚拟桌面。只还原所选窗口，不调用本桌面的找回、切换收起逻辑。
    if (IsIconic(window) && !RequestWindowShow({window,pid,thread},SW_RESTORE)) return false;
    return SetForegroundWindow(focus) != FALSE || GetForegroundWindow() == focus;
}

bool WindowService::Minimize(HWND handle) {
    const auto target=CurrentWindow(handle);
    return target && (IsIconic(handle) || RequestWindowShow(*target,SW_MINIMIZE));
}

bool WindowService::IsDesktopForeground(HWND window) {
    wchar_t name[64];
    return window && GetClassNameW(window, name, static_cast<int>(std::size(name))) &&
           DesktopClass(name) && ProcessId(window)==ProcessId(GetShellWindow());
}

HMONITOR WindowService::DesktopPoint(POINT point) {
    const auto hit=WindowFromPoint(point);
    const auto root=GetAncestor(hit,GA_ROOT);
    const auto shell=ProcessId(GetShellWindow());
    wchar_t host[64],part[64];
    if (!shell || ProcessId(root)!=shell || ProcessId(hit)!=shell ||
        !GetClassNameW(root,host,64) || !DesktopClass(host) || !GetClassNameW(hit,part,64)) return {};
    const std::wstring_view child=part;
    if (child==L"SysListView32") {
        // 系统图标可见时，只接受列表空白。无法确认命中的位置就保留现有窗口。
        Microsoft::WRL::ComPtr<IAccessible> object;
        VARIANT id{},role{};
        const bool blank=SUCCEEDED(AccessibleObjectFromPoint(point,&object,&id)) && object &&
            id.vt==VT_I4 && id.lVal==CHILDID_SELF && SUCCEEDED(object->get_accRole(id,&role)) &&
            role.vt==VT_I4 && role.lVal==ROLE_SYSTEM_LIST;
        VariantClear(&role);
        VariantClear(&id);
        if (!blank) return {};
    } else if (hit!=root && child!=L"SHELLDLL_DefView") return {};
    return MonitorFromPoint(point,MONITOR_DEFAULTTONULL);
}

bool WindowService::IsFullScreen() {
    HWND window = GetForegroundWindow();
    if (!IsWindowVisible(window) || IsIconic(window) || ProcessId(window) == GetCurrentProcessId()) return false;
    wchar_t name[64];
    if (!GetClassNameW(window, name, static_cast<int>(std::size(name))) || ShellClass(name))
        return false;
    if (IsZoomed(window) && (GetWindowLongPtrW(window, GWL_STYLE) & WS_CAPTION) == WS_CAPTION)
        return false;
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    RECT bounds{};
    if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor))
        return false;
    if (FAILED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS,
                                     &bounds, sizeof(bounds))) &&
        !GetWindowRect(window, &bounds)) return false;
    const RECT& screen = monitor.rcMonitor;
    return bounds.left <= screen.left && bounds.top <= screen.top &&
           bounds.right >= screen.right && bounds.bottom >= screen.bottom;
}

} // namespace lume
