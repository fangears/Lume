#include "Services/WindowService.h"
#include <shobjidl.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstdlib>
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
    const auto items = service.Snapshot();
    for (const auto& item : items) {
        Expect(item.monitor != nullptr);
        Expect(!service.EnsureCurrentDesktop(item.handle, desktop));
        BOOL current{};
        if (manager && SUCCEEDED(manager->IsWindowOnCurrentVirtualDesktop(item.handle, &current)) &&
            IsWindow(item.handle) && desktop == service.CurrentDesktop())
            Expect(current != FALSE);
    }
}
