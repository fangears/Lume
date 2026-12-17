#include "Services/SystemStatus.h"
#include "Services/QuickSettings.h"
#include "Services/TrayService.h"
#include <cstdio>
#include <string_view>

namespace {
using namespace lume;

bool read(HWND host,UINT message,StatusService& service,SystemStatus& result) {
    const auto deadline=GetTickCount64()+5000;
    MSG msg{};
    bool received=false;
    while (GetTickCount64()<deadline) {
        while (PeekMessageW(&msg,host,message,message,PM_REMOVE)) {
            result=service.Snapshot();
            received=true;
            if (result.bluetooth!=Bluetooth::Unknown) return true;
        }
        MsgWaitForMultipleObjects(0,nullptr,FALSE,100,QS_POSTMESSAGE);
    }
    return received;
}

// 仅在手动指定参数时核对。不会打开面板、模拟输入或读取网络和设备名称。
int probeQuickSettings() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const auto panel=QuickSettingsWindow();
    if (!panel) return 77;
    RECT bounds{};
    if (!GetWindowRect(panel,&bounds)) return 2;
    // 外壳容器包含大片透明区域。核对面板主体确实可命中，排除空壳或尚未完成的动画。
    int hits{};
    const auto x=(bounds.left+bounds.right)/2;
    for (auto y=bounds.bottom-24;y>bounds.top;y-=36)
        if (GetAncestor(WindowFromPoint({x,y}),GA_ROOT)==panel) ++hits;
    const auto focused=GetForegroundWindow()==panel;
    std::printf("系统快速设置，%ld x %ld，可命中点 %d，前台 %d。\n",
                bounds.right-bounds.left,bounds.bottom-bounds.top,hits,int(focused));
    return hits && focused?0:1;
}
}

int main(int argc,char** argv) {
    if (argc==2 && std::string_view(argv[1])=="--probe-quick-settings") return probeQuickSettings();
    constexpr UINT first=WM_APP+1,second=WM_APP+2;
    const HWND host=CreateWindowW(L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,nullptr,nullptr);
    if (argc==2 && std::string_view(argv[1])=="--probe-tray-control") {
        TrayService tray;
        if (!host || !tray.Start(host,first)) return 2;
        const auto limit=GetTickCount64()+3500;
        MSG result{};
        while (!PeekMessageW(&result,host,first,first,PM_REMOVE) && GetTickCount64()<limit)
            MsgWaitForMultipleObjects(0,nullptr,FALSE,75,QS_POSTMESSAGE);
        const auto found=tray.CanQuickSettings();
        tray.Stop();
        DestroyWindow(host);
        std::printf("快速设置系统按钮 %d。\n",int(found));
        return found?0:77;
    }
    StatusService service;
    if (!host || service.Start(nullptr,first) || service.Start(host,0) ||
        service.Start(host,WM_CLOSE) || service.Start(host,0x10000)) return 1;
    if (!service.Start(host,first) || !service.Start(host,first)) return 2;
    SystemStatus values;
    if (!read(host,first,service,values)) return 3;
    // 不假设机器具有特定的无线硬件、扬声器或联网能力。
    if (values.bars < -1 || values.bars>5 || values.volume < -1 || values.volume>100 ||
        (values.volume==-1 && values.muted) || (values.network!=Connection::Wireless && values.bars!=-1)) return 4;
    std::printf("网络状态编号 %d，无线信号 %d，蓝牙状态编号 %d，音量%s\n",int(values.network),values.bars,
                int(values.bluetooth),values.volume<0?"不可用":"可读");
    for (int i=0;i<200;++i) service.Refresh(i%2==0);
    service.Stop();
    service.Refresh();
    if (service.Snapshot()!=SystemStatus{}) return 5;
    MSG msg{};
    while (PeekMessageW(&msg,host,first,first,PM_REMOVE)) {}
    if (!service.Start(host,second) || !read(host,second,service,values)) return 6;
    if (PeekMessageW(&msg,host,first,first,PM_REMOVE)) return 7;
    service.Stop();
    DestroyWindow(host);
    return 0;
}
