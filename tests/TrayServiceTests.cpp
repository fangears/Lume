#include "Services/TrayService.h"

#include <cstdio>
#include <cstdlib>
#include <limits>
#include <set>
#include <source_location>

namespace {
using namespace lume;

void CheckTray(bool value,std::source_location where=std::source_location::current()) {
    if (value) return;
    std::fprintf(stderr,"托盘测试失败，第 %u 行。\n",where.line());
    std::abort();
}

bool WaitForSnapshot(HWND window,UINT message) {
    const auto deadline=GetTickCount64()+8000;
    for (;;) {
        MSG msg{};
        if (PeekMessageW(&msg,window,message,message,PM_REMOVE))
            return msg.message==message && msg.wParam==0 && msg.lParam==0;
        const auto now=GetTickCount64();
        if (now>=deadline) return false;
        if (MsgWaitForMultipleObjectsEx(0,nullptr,static_cast<DWORD>(deadline-now),QS_POSTMESSAGE,0)
            !=WAIT_OBJECT_0) return false;
    }
}

void CheckItems(const std::vector<TrayItem>& items) {
    std::set<std::uint64_t> ids;
    const auto board=FindWindowW(L"Lume.Desktop.Board.1",nullptr);
    for (const auto& item:items) {
        CheckTray(item.id && item.id!=std::numeric_limits<std::uint64_t>::max());
        CheckTray(ids.insert(item.id).second && !item.tooltip.empty());
        CheckTray(item.tooltip.find_first_of(L"\r\n")==std::wstring::npos);
        CheckTray(!item.IsCallback(board) && !item.IsCallback(nullptr));
        CheckTray(item.tooltip!=L"Lume · 桌面分区" && item.tooltip!=L"Lume · 桌面分区  (Ctrl + Alt + D)");
        for (const auto gesture:{TrayGesture::Click,TrayGesture::Context,TrayGesture::DoubleClick})
            CheckTray(item.SameTarget(item,gesture)==item.CanRequest(gesture));
        if (!item.exePath.empty()) {
            CheckTray(item.exePath.size()>7 && item.exePath.substr(1,2)==L":\\");
            CheckTray(_wcsicmp(item.exePath.c_str()+item.exePath.size()-4,L".exe")==0);
        }
        if (item.icon) {
            ICONINFO info{};
            CheckTray(GetIconInfo(item.icon,&info) && info.fIcon);
            if (info.hbmColor) DeleteObject(info.hbmColor);
            if (info.hbmMask) DeleteObject(info.hbmMask);
        }
    }
}
} // namespace

void TestTrayService() {
    using namespace lume;
    // 用模拟项目验证过期点击，测试期间不调用任何系统托盘按钮。
    TrayItem pressed;
    pressed.id=9;
    pressed.canInvoke=true;
    pressed.tooltip=L"示例应用";
    auto current=pressed;
    CheckTray(pressed.SameTarget(current));
    CheckTray(pressed.Supports(TrayGesture::Click) && !pressed.Supports(TrayGesture::Context) &&
              !pressed.Supports(TrayGesture::DoubleClick) && !pressed.Supports(static_cast<TrayGesture>(99)));
    auto menu=pressed;
    menu.canInvoke=false;
    menu.canContext=true;
    CheckTray(!menu.SameTarget(menu) && menu.SameTarget(menu,TrayGesture::Context));
    CheckTray(!menu.SameTarget(pressed,TrayGesture::Context) && !pressed.SameTarget(menu,TrayGesture::Context));
    auto twice=pressed;
    twice.canDoubleClick=true;
    CheckTray(twice.SameTarget(twice,TrayGesture::DoubleClick) && !twice.SameTarget(pressed,TrayGesture::DoubleClick));
    current.exePath=L"C:\\Example\\Changed.exe";
    CheckTray(!pressed.SameTarget(current));
    current=pressed;
    current.id=10;
    CheckTray(!pressed.SameTarget(current));
    current=pressed;
    current.tooltip=L"另一应用";
    CheckTray(!pressed.SameTarget(current));
    current=pressed;
    current.canInvoke=false;
    CheckTray(!pressed.SameTarget(current));
    current=pressed;
    current.overflow=true;
    CheckTray(!pressed.SameTarget(current));
    // 折叠区只有图标和程序路径时，没有可调用的系统按钮。
    current.canInvoke=false;
    current.exePath=L"C:\\Example\\Example.exe";
    CheckTray(!current.SameTarget(current) && !current.IsCallback(nullptr));
    constexpr UINT ready=WM_APP+160;
    const HWND receiver=CreateWindowExW(0,L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,nullptr,nullptr);
    CheckTray(receiver!=nullptr);
    std::vector<TrayItem> saved;
    {
        TrayService service;
        CheckTray(!service.Start(nullptr,ready) && !service.Start(receiver,WM_PAINT));
        CheckTray(!service.Start(receiver,ready,ready) && !service.Start(receiver,ready,WM_CLOSE));
        CheckTray(service.Snapshot().empty() && !service.CanExpand());
        CheckTray(!service.Invoke(0) && !service.Expand());
        CheckTray(service.Start(receiver,ready,ready+10));
        for (int i=0;i<64;++i) service.Refresh();
        CheckTray(WaitForSnapshot(receiver,ready));
        saved=service.Snapshot();
        CheckItems(saved);
        CheckTray(!service.Invoke(0,TrayGesture::Context) &&
                  !service.Invoke(std::numeric_limits<std::uint64_t>::max(),TrayGesture::DoubleClick));
        service.Stop();
        service.Stop();
        service.Refresh();
        CheckTray(service.Snapshot().empty() && !service.CanExpand());
        CheckTray(service.Start(receiver,ready+1));
        CheckTray(WaitForSnapshot(receiver,ready+1));
        CheckItems(service.Snapshot());
    }
    // 服务停止或被销毁后，仍有人持有的快照不能留下失效图标。
    CheckItems(saved);
    CheckTray(DestroyWindow(receiver)!=FALSE);
}
