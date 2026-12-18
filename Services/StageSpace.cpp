#include "StageSpace.h"
#include <dwmapi.h>
#include <shellapi.h>
#include <algorithm>
#include <string_view>

namespace lume {
namespace {
bool equal(const RECT& a,const RECT& b) {
    return EqualRect(&a,&b)!=FALSE;
}
bool apply(HWND window,RECT r) {
    return SetWindowPos(window,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,
        SWP_ASYNCWINDOWPOS|SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOOWNERZORDER)!=FALSE;
}
constexpr LONG_PTR frameStyle=WS_CAPTION|WS_THICKFRAME|WS_POPUP|WS_MAXIMIZE;
bool eligible(HWND window) {
    const auto style=GetWindowLongPtrW(window,GWL_STYLE),extra=GetWindowLongPtrW(window,GWL_EXSTYLE);
    if (style&(WS_CHILD|WS_DISABLED) || (extra&(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_DLGMODALFRAME)) ||
        GetWindow(window,GW_OWNER) || IsHungAppWindow(window) ||
        (IsZoomed(window) && (style&WS_CAPTION)==WS_CAPTION)) return false;
    wchar_t name[80]{};
    if (!GetClassNameW(window,name,80)) return false;
    for (auto special:{L"Progman",L"WorkerW",L"Shell_TrayWnd",L"Shell_SecondaryTrayWnd",L"#32770"})
        if (std::wstring_view(name)==special) return false;
    QUERY_USER_NOTIFICATION_STATE mode{};
    return FAILED(SHQueryUserNotificationState(&mode)) || mode!=QUNS_RUNNING_D3D_FULL_SCREEN;
}
bool nearRect(const RECT& a,const RECT& b,LONG tol=2) {
    return std::abs(a.left-b.left)<=tol && std::abs(a.top-b.top)<=tol &&
           std::abs(a.right-b.right)<=tol && std::abs(a.bottom-b.bottom)<=tol;
}
} // namespace

StageDisplay StageDisplay::Describe(HMONITOR screen,int index) {
    MONITORINFOEXW info{};
    info.cbSize=sizeof(info);
    if (!GetMonitorInfoW(screen,&info)) return {};
    DISPLAY_DEVICEW device{};
    device.cb=sizeof(device);
    const bool found=EnumDisplayDevicesW(info.szDevice,0,&device,EDD_GET_DEVICE_INTERFACE_NAME)!=FALSE;
    const std::wstring_view id=found && device.DeviceID[0]?device.DeviceID:info.szDevice;
    std::uint64_t key=14695981039346656037ULL;
    for (auto c:id) {
        if (c>=L'a' && c<=L'z') c-=L'a'-L'A';
        key=(key^static_cast<unsigned>(c))*1099511628211ULL;
    }
    auto name=index==0?std::wstring(L"主屏"):L"屏幕 "+std::to_wstring(index+1);
    const auto r=info.rcMonitor;
    name+=L"  ·  "+std::to_wstring(r.right-r.left)+L" × "+std::to_wstring(r.bottom-r.top);
    return {screen,key,std::move(name),r};
}

RECT StageSpace::Frame(RECT screen,RECT reserved,RECT bounds,RECT visible,bool right) {
    if (IsRectEmpty(&screen) || IsRectEmpty(&reserved) || IsRectEmpty(&bounds) || IsRectEmpty(&visible) ||
        reserved.left<screen.left || reserved.right>screen.right || reserved.bottom<=screen.top ||
        reserved.top>=screen.bottom || (right?reserved.left-screen.left:screen.right-reserved.right)<320) return {};
    // 拒绝跨屏铺开、贴靠、原本只是很大的普通窗口。允许数像素不可见边框。
    auto covered=[](RECT r,RECT s) {
        return r.left<=s.left && r.top<=s.top && r.right>=s.right && r.bottom>=s.bottom &&
               s.left-r.left<=24 && s.top-r.top<=24 && r.right-s.right<=24 && r.bottom-s.bottom<=24;
    };
    if (!covered(visible,screen) || !covered(bounds,screen) ||
        (right?bounds.right<visible.right:bounds.left>visible.left)) return {};
    if (right) bounds.right+=reserved.left-visible.right;
    else bounds.left+=reserved.right-visible.left;
    return bounds;
}

bool StageSpace::Record::Matches() const {
    DWORD owner{};
    MONITORINFO info{sizeof(info)};
    return GetWindowThreadProcessId(window,&owner)==thread && owner==pid &&
        MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST)==screen &&
        GetMonitorInfoW(screen,&info) && equal(monitor,info.rcMonitor);
}
bool StageSpace::Record::SameEdge(RECT side,bool onRight) const {
    // 顶底栏或任务栏高度改变不影响侧边预留，只有朝向和靠近窗口的边缘需要比较。
    return !IsRectEmpty(&side) && onRight==right && (right?reserved.left==side.left:reserved.right==side.right);
}
bool StageSpace::Record::Owned() const {
    // 只更新本程序确实做过、且未被用户或应用再次改变的尺寸。切换屏幕、退出全屏后不改动。
    RECT bounds{};
    if (result==Result::Rejected || !Matches() || !IsWindowVisible(window) || IsIconic(window) ||
        (GetWindowLongPtrW(window,GWL_STYLE)&frameStyle)!=style || !GetWindowRect(window,&bounds)) return false;
    return nearRect(bounds,fitted) || (result==Result::Pending && (nearRect(bounds,original) || nearRect(bounds,previous)));
}
void StageSpace::Record::Release() const {
    if (Owned()) apply(window,original);
}
void StageSpace::Restore() {
    for (const auto& record:managed_) record.Release();
    managed_.clear();
}
void StageSpace::Forget(HWND window) {
    std::erase_if(managed_,[&](const auto& record){return record.window==window;});
}
UINT StageSpace::RecheckDelay(HWND window) const {
    const auto it=std::ranges::find(managed_,window,&Record::window);
    if (it==managed_.end() || it->result!=Result::Pending) return 0;
    // 先在一帧后核实，只有窗口还未响应时才等到观察期结束。不轮询、不重发。
    const auto age=GetTickCount64()-it->sent;
    return age<15 || age>=240 ? 16u : static_cast<UINT>(256-age);
}
bool StageSpace::Retarget(Record& record,RECT reserved,bool right) {
    // 已经缩过的全屏窗口直接从原始可见边框计算新目标。换边时只改一次尺寸。
    const auto target=Frame(record.monitor,reserved,record.original,record.visible,right);
    if (IsRectEmpty(&target) || !record.Owned() || !eligible(record.window) ||
        !apply(record.window,target)) return false;
    ++changes_;
    record.previous=record.fitted;
    record.fitted=target;
    record.reserved=reserved;
    record.right=right;
    record.sent=GetTickCount64();
    RECT bounds{};
    record.result=GetWindowRect(record.window,&bounds) && equal(bounds,target)?Result::Fitted:Result::Pending;
    return true;
}
void StageSpace::Reconcile(const BarSpace& bars) {
    for (auto it=managed_.begin();it!=managed_.end();) {
        if (it->Matches()) {
            const auto side=bars.Side(it->screen);
            const bool right=bars.Right(it->screen);
            if (it->SameEdge(side,right) || Retarget(*it,side,right)) {++it;continue;}
            it->Release();
        }
        it=managed_.erase(it);
    }
}

StageSpace::Result StageSpace::Fit(HWND window,DWORD pid,HMONITOR screen,RECT reserved,bool fullscreen,bool right) {
    DWORD owner{};
    const auto thread=GetWindowThreadProcessId(window,&owner);
    if (!window || !pid || !thread || owner!=pid || !screen || IsRectEmpty(&reserved) ||
        !IsWindowVisible(window) || IsIconic(window) ||
        MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST)!=screen) return Result::Native;
    MONITORINFO monitor{sizeof(monitor)};
    RECT bounds{};
    if (!GetMonitorInfoW(screen,&monitor) || !GetWindowRect(window,&bounds)) return Result::Native;
    const auto style=GetWindowLongPtrW(window,GWL_STYLE)&frameStyle;
    const auto it=std::ranges::find(managed_,window,&Record::window);
    if (it!=managed_.end()) {
        if (it->pid==pid && it->thread==thread && it->screen==screen && it->style==style &&
            equal(it->monitor,monitor.rcMonitor)) {
            if (!it->SameEdge(reserved,right)) {
                if (Retarget(*it,reserved,right)) return it->result;
                it->Release();
            } else if (nearRect(it->fitted,bounds)) return it->result=Result::Fitted;
            else if ((fullscreen && (nearRect(it->original,bounds) ||
                      (bounds.left<=monitor.rcMonitor.left && bounds.top<=monitor.rcMonitor.top &&
                       bounds.right>=monitor.rcMonitor.right && bounds.bottom>=monitor.rcMonitor.bottom))) ||
                     (it->result==Result::Pending && nearRect(it->previous,bounds))) {
                if (it->result==Result::Pending && GetTickCount64()-it->sent<240) return Result::Pending;
                if (!nearRect(it->original,bounds)) it->Release();
                // 自绘窗口会主动把自己铺回整屏。不能与它互相抢尺寸、反复触发位置事件。
                if (it->result!=Result::Rejected) ++rejections_;
                return it->result=Result::Rejected;
            }
        }
        managed_.erase(it);
    }
    if (!fullscreen || !eligible(window)) return Result::Native;
    RECT visible{};
    if (FAILED(DwmGetWindowAttribute(window,DWMWA_EXTENDED_FRAME_BOUNDS,&visible,sizeof(visible))))
        visible=bounds;
    const auto target=Frame(monitor.rcMonitor,reserved,bounds,visible,right);
    if (IsRectEmpty(&target) || GetWindowThreadProcessId(window,&owner)!=thread || owner!=pid)
        return Result::Native;
    std::erase_if(managed_,[](const auto& r){return !r.Matches();});
    if (managed_.size()>=64) return Result::Native;
    Record rec{window,pid,thread,screen,monitor.rcMonitor,reserved,bounds,visible,target,bounds,style,GetTickCount64(),right};
    if (!apply(window,target)) {
        ++rejections_;
        rec.result=Result::Rejected;
    } else {
        ++changes_;
        if (GetWindowRect(window,&bounds) && equal(target,bounds)) rec.result=Result::Fitted;
    }
    managed_.push_back(rec);
    return rec.result;
}
} // namespace lume
