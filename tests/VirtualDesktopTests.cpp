#include "Services/WindowService.h"
#include <shobjidl.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <source_location>

using namespace lume;

namespace {
void Expect(bool condition, std::source_location where = std::source_location::current()) {
    if (condition) return;
    std::fprintf(stderr, "虚拟桌面测试失败，第 %u 行。\n", where.line());
    std::abort();
}
} // namespace

void TestVirtualDesktops() {
    const GUID ids[] = {{1}, {2}, {3}};
    auto second = VirtualDesktopInfo::FromIds(ids, ids[1]);
    Expect(second.id == ids[1] && second.index == 2 && second.count == 3);
    Expect(second.Label() == L"桌面 2 / 3");
    second.name = L"工作";
    Expect(second.Label() == L"工作 2 / 3");
    Expect(VirtualDesktopInfo::FromIds({}, ids[0]).Label() == L"当前桌面");
    Expect(!VirtualDesktopInfo::FromIds(ids, {}).index);
    Expect(!VirtualDesktopInfo::FromIds(ids, GUID{4}).index);
    const GUID broken[] = {{1}, {}};
    Expect(!VirtualDesktopInfo::FromIds(broken, ids[0]).index);
    const GUID ambiguous[] = {ids[0],ids[1],ids[0]};
    Expect(!VirtualDesktopInfo::FromIds(ambiguous,ids[0]).index);
    Expect(VirtualDesktopInfo::FromIds({ids, 1}, {}).index == 1);
    const GUID reordered[] = {ids[2], ids[0], ids[1]};
    Expect(VirtualDesktopInfo::FromIds(reordered, ids[1]).index == 3);

    WindowService service;
    auto desktop = service.CurrentDesktop();
    if (desktop.index)
        Expect(desktop.index > 0 && desktop.index <= desktop.count && desktop.id != GUID{});
    Expect(!service.EnsureCurrentDesktop(nullptr, desktop));
    Expect(!service.EnsureCurrentDesktop(GetDesktopWindow(), desktop));
    HWND target = CreateWindowW(L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    Expect(target != nullptr);
    Expect(!service.EnsureCurrentDesktop(target, desktop));
    WindowItem invalid;
    invalid.handle = target;
    invalid.processId = GetCurrentProcessId();
    invalid.desktopId = ids[2];
    invalid.desktopIndex = 3;
    Expect(!service.ActivateOther({}) && !service.ActivateOther(invalid));
    invalid.processId = 0;
    Expect(!service.ActivateOther(invalid));
    Expect(!service.WatchDesktops(target, 0));
    constexpr UINT notify = WM_APP + 65;
    if (service.WatchDesktops(target, notify)) {
        for (int i = 0; i < 32; ++i) {
            Expect(service.WatchDesktops(target, notify));
            Expect(service.WatchDesktops(nullptr, 0));
        }
    }
    DestroyWindow(target);

    Microsoft::WRL::ComPtr<IVirtualDesktopManager> manager;
    CoCreateInstance(CLSID_VirtualDesktopManager, nullptr, CLSCTX_INPROC_SERVER,
                     IID_PPV_ARGS(manager.GetAddressOf()));
    const auto previous = service.Snapshot();
    std::vector<WindowItem> others{invalid};
    const auto items = service.Snapshot(&others);
    std::set<HWND> handles;
    for (const auto& item : items) {
        Expect(item.monitor && item.handle && handles.insert(item.handle).second);
        Expect(item.desktopIndex == 0 && item.desktopId == GUID{});
        const auto it = std::ranges::find(previous,item.handle,&WindowItem::handle);
        if (it != previous.end() && it->processId == item.processId) Expect(it->icon == item.icon);
        Expect(!service.EnsureCurrentDesktop(item.handle, desktop));
        BOOL current{};
        if (manager && SUCCEEDED(manager->IsWindowOnCurrentVirtualDesktop(item.handle, &current)) &&
            IsWindow(item.handle) && desktop == service.CurrentDesktop())
            Expect(current != FALSE);
    }
    // 检查系统报告的真实归属。常规测试只读，不向用户窗口发送激活或还原请求。
    for (const auto& item : others) {
        Expect(item.monitor && item.handle && handles.insert(item.handle).second);
        Expect(!item.isActive && item.desktopIndex > 0 && item.desktopId != GUID{});
        Expect(manager && item.processId && item.processId != GetCurrentProcessId());
        if (desktop != service.CurrentDesktop()) continue;
        Expect(item.desktopIndex <= desktop.count && item.desktopIndex != desktop.index &&
               item.desktopId != desktop.id);
        BOOL current{};
        GUID live{};
        if (SUCCEEDED(manager->IsWindowOnCurrentVirtualDesktop(item.handle,&current)) &&
            SUCCEEDED(manager->GetWindowDesktopId(item.handle,&live)) &&
            IsWindow(item.handle) && desktop == service.CurrentDesktop())
            Expect(!current && live == item.desktopId);
    }
    const auto saved = others;
    service.Snapshot(&others);
    for (const auto& item : others) {
        const auto it = std::ranges::find(saved,item.handle,&WindowItem::handle);
        if (it != saved.end() && it->processId == item.processId) Expect(it->icon == item.icon);
    }
    // 默认接口始终只返回本桌面，传入额外列表不改变后续调用的语义。
    for (const auto& item : service.Snapshot()) Expect(!item.desktopIndex && item.desktopId == GUID{});
}
