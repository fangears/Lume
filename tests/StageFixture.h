#pragma once
// 只在未切换到前台的私有桌面运行。用真实窗口验证收起、还原、位置和异步确认。
// 该桌面没有虚拟桌面服务，测试提供归属、前台和外部应用的身份信息。
#include "Services/StageManager.h"
#include "Services/SnapLayout.h"
#include <shobjidl.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstdio>
#include <source_location>
#include <stdexcept>

namespace fixture {
constexpr GUID desktop{22};
std::unordered_map<HWND,lume::snap::Pane> panes;
HWND focus{},remote{};
HWND WINAPI foreground() {return focus;}
BOOL WINAPI activate(HWND window) {focus=window;return TRUE;}
// 只延迟指定的测试窗口，让每一步窗口快照都能确定地落在两条异步命令之间。
HWND delayed{},interruptAfter{};
HWND denied{};
std::vector<int> queued;
ULONGLONG testTime{};
ULONGLONG WINAPI ticks() {return testTime?testTime:GetTickCount64();}
BOOL WINAPI post(HWND window,int command) {
    if (window==denied) {
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    if (window==interruptAfter) focus=nullptr;
    if (window!=delayed) return ShowWindowAsync(window,command);
    queued.push_back(command);
    return TRUE;
}
bool sameProcess{};
DWORD WINAPI controller() {return sameProcess?GetCurrentProcessId():0;}
struct Manager final : IVirtualDesktopManager {
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** out) override {
        if (id!=IID_IUnknown && id!=IID_IVirtualDesktopManager) return E_NOINTERFACE;
        *out=static_cast<IVirtualDesktopManager*>(this);
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {return 2;}
    ULONG STDMETHODCALLTYPE Release() override {return 1;}
    HRESULT STDMETHODCALLTYPE IsWindowOnCurrentVirtualDesktop(HWND h,BOOL* here) override {
        *here=h!=remote;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetWindowDesktopId(HWND h,GUID* id) override {
        *id=h==remote?GUID{23}:desktop;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE MoveWindowToDesktop(HWND,REFGUID) override {return E_NOTIMPL;}
};
HRESULT manager(REFCLSID cls,IUnknown*,DWORD,REFIID iid,void** out) {
    static Manager value;
    return cls==CLSID_VirtualDesktopManager?value.QueryInterface(iid,out):E_NOINTERFACE;
}
}

// 私有桌面没有贴靠助手，只替换它提供的状态和边界。分组计算与所有收起、还原操作走产品代码。
namespace lume::fixture_snap {
using snap::Pane;
using snap::Group;
using snap::Complete;
std::optional<Pane> Read(HWND h,bool includeFloating) {
    const auto it=fixture::panes.find(h);
    if (it!=fixture::panes.end() && (includeFloating || it->second.arranged)) return it->second;
    return {};
}
}
#define snap fixture_snap
#define GetCurrentProcessId fixture::controller
#define GetForegroundWindow fixture::foreground
#define SetForegroundWindow fixture::activate
#define CoCreateInstance fixture::manager
#define ShowWindowAsync fixture::post
#define GetTickCount64 fixture::ticks
#include "Services/StageManager.cpp"
#undef snap
#undef GetTickCount64
#undef ShowWindowAsync
#undef CoCreateInstance
#undef SetForegroundWindow
#undef GetForegroundWindow
#undef GetCurrentProcessId

namespace fixture {
using namespace lume;
void require(bool ok,std::source_location where=std::source_location::current()) {
    if (!ok) throw std::runtime_error("台前调度实窗测试失败，第 "+std::to_string(where.line())+" 行");
}
void pump() {
    MSG msg{};
    while (PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) DispatchMessageW(&msg);
}
} // namespace fixture
