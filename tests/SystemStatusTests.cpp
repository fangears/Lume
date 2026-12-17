#include "Services/SystemStatus.h"
#include <cstdio>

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
}

int main() {
    constexpr UINT first=WM_APP+1,second=WM_APP+2;
    const HWND host=CreateWindowW(L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,nullptr,nullptr);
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
