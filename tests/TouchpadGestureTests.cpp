// 用私有桌面和模拟设备验证真实注册、消息派送与回收。不读取实际设备输入。
#include <windows.h>
#include <hidsdi.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <source_location>
#include <stdexcept>
#include <string>
#include <vector>

namespace fixture {
void require(bool ok,std::source_location at=std::source_location::current()) {
    if (!ok) throw std::runtime_error("触控板测试失败，第 "+std::to_string(at.line())+" 行");
}
constexpr UINT notice=WM_APP+201;
const HANDLE pad=reinterpret_cast<HANDLE>(UINT_PTR(77));
const HANDLE secondPad=reinterpret_cast<HANDLE>(UINT_PTR(79));
bool present{},failList{};
RAWINPUTDEVICE lastRegistration{};
BOOL registerDevices(PCRAWINPUTDEVICE entries,UINT count,UINT bytes) {
    if (count==1 && !(entries->dwFlags&RIDEV_REMOVE)) lastRegistration=*entries;
    return RegisterRawInputDevices(entries,count,bytes);
}
USHORT slots=2,maximum=5;
struct Finger {USHORT x{},y{};UCHAR id{},flags{};};
struct Report {
    BYTE report{7},count{};
    ULONG scan{};
    std::array<Finger,10> fingers{};
    BYTE button{};
};
struct Packet {
    RAWINPUTHEADER header{RIM_TYPEHID,0,pad,RIM_INPUTSINK};
    DWORD bytes{sizeof(Report)},count{};
    std::array<Report,64> data{};
} packet;
static_assert(offsetof(Packet,data)==offsetof(RAWINPUT,data.hid.bRawData));

UINT list(RAWINPUTDEVICELIST* devices,UINT*,UINT) {
    if (failList) {SetLastError(ERROR_ACCESS_DENIED);return UINT(-1);}
    if (present) devices[0]={pad,RIM_TYPEHID};
    return present?1:0;
}
UINT info(HANDLE h,UINT what,void* output,UINT* size) {
    if (what==RIDI_DEVICEINFO) {
        auto& d=*static_cast<RID_DEVICE_INFO*>(output);
        d.dwType=RIM_TYPEHID;
        d.hid.usUsagePage=13;
        d.hid.usUsage=h==pad || h==secondPad?5:4; // 其他设备为触摸屏。
        return sizeof(d);
    }
    if (what!=RIDI_PREPARSEDDATA) return UINT(-1);
    *size=8;
    return output?8:0;
}
UINT raw(HRAWINPUT h,UINT action,void* data,UINT* size,UINT) {
    if (h!=reinterpret_cast<HRAWINPUT>(&packet) || action!=RID_INPUT) return UINT(-1);
    if (!data) {*size=packet.header.dwSize;return 0;}
    if (*size<packet.header.dwSize) {SetLastError(ERROR_INSUFFICIENT_BUFFER);return UINT(-1);}
    std::memcpy(data,&packet,packet.header.dwSize);
    return packet.header.dwSize;
}
LRESULT WINAPI def(HWND h,UINT msg,WPARAM w,LPARAM l) {
    return msg==WM_INPUT?0:DefWindowProcW(h,msg,w,l);
}
NTSTATUS caps(PHIDP_PREPARSED_DATA,HIDP_CAPS* c) {
    c->UsagePage=13;c->Usage=5;c->InputReportByteLength=sizeof(Report);
    c->NumberInputValueCaps=USHORT(2+slots*3);
    c->NumberInputButtonCaps=USHORT(1+slots*2);
    c->NumberInputDataIndices=USHORT(3+slots*5);
    return HIDP_STATUS_SUCCESS;
}
NTSTATUS fields(HIDP_REPORT_TYPE,HIDP_VALUE_CAPS* values,USHORT*,PHIDP_PREPARSED_DATA) {
    auto add=[&](int page,int usage,int link,int index,int max) {
        auto& c=*values++;
        c.UsagePage=USHORT(page);c.NotRange.Usage=USHORT(usage);c.LinkCollection=USHORT(link);
        c.ReportID=7;c.NotRange.DataIndex=USHORT(index);c.LogicalMax=max;
        c.PhysicalMax=max;c.Units=0x11;c.UnitsExp=14;c.BitSize=16;c.ReportCount=1;
    };
    add(13,0x54,0,0,maximum);
    add(13,0x56,0,1,65535);
    // 能力数组与报告的触点次序不同，解码时应按数据索引定位。
    for (int i=slots-1;i>=0;--i) {
        add(13,0x51,i+1,3+i*5,255);
        add(1,0x30,i+1,6+i*5,1100);
        add(1,0x31,i+1,7+i*5,700);
    }
    return HIDP_STATUS_SUCCESS;
}
NTSTATUS switches(HIDP_REPORT_TYPE,HIDP_BUTTON_CAPS* buttons,USHORT*,PHIDP_PREPARSED_DATA) {
    auto add=[&](int page,int usage,int link,int index) {
        auto& c=*buttons++;
        c.UsagePage=USHORT(page);c.NotRange.Usage=USHORT(usage);c.LinkCollection=USHORT(link);
        c.ReportID=7;c.NotRange.DataIndex=USHORT(index);
    };
    add(9,1,0,2);
    for (int i=0;i<slots;++i) {add(13,0x42,i+1,4+i*5);add(13,0x47,i+1,5+i*5);}
    return HIDP_STATUS_SUCCESS;
}
ULONG capacity(HIDP_REPORT_TYPE,PHIDP_PREPARSED_DATA) {return 3+5*slots;}
NTSTATUS data(HIDP_REPORT_TYPE,HIDP_DATA* out,ULONG* n,PHIDP_PREPARSED_DATA,PCHAR bytes,ULONG size) {
    if (size!=sizeof(Report) || *n<capacity(HidP_Input,nullptr)) return HIDP_STATUS_INVALID_REPORT_LENGTH;
    Report report;
    std::memcpy(&report,bytes,size);
    *n=0;
    auto add=[&](int index,ULONG raw){
        auto& v=out[(*n)++];
        v.DataIndex=USHORT(index);v.RawValue=raw;
    };
    add(0,report.count);add(1,report.scan);
    if (report.button) add(2,1);
    for (int i=0;i<slots;++i) {
        const auto& f=report.fingers[i];
        add(3+i*5,f.id);
        if (f.flags&1) add(4+i*5,1);
        if (f.flags&2) add(5+i*5,1);
        add(6+i*5,f.x);add(7+i*5,f.y);
    }
    return HIDP_STATUS_SUCCESS;
}
} // namespace fixture

#define GetRawInputDeviceList fixture::list
#define RegisterRawInputDevices fixture::registerDevices
#define GetRawInputDeviceInfoW fixture::info
#define GetRawInputData fixture::raw
#define DefWindowProcW fixture::def
#define HidP_GetCaps fixture::caps
#define HidP_GetValueCaps fixture::fields
#define HidP_GetButtonCaps fixture::switches
#define HidP_MaxDataListLength fixture::capacity
#define HidP_GetData fixture::data
#include "Services/TouchpadGesture.cpp"
#undef HidP_GetData
#undef HidP_MaxDataListLength
#undef HidP_GetButtonCaps
#undef HidP_GetValueCaps
#undef HidP_GetCaps
#undef DefWindowProcW
#undef GetRawInputData
#undef GetRawInputDeviceInfoW
#undef GetRawInputDeviceList
#undef RegisterRawInputDevices

namespace fixture {
using Service=lume::TouchpadGesture;
using Event=Service::Event;
using Status=Service::Status;
using Points=std::array<lume::Contact,4>;
Points pose(double r) {
    return {{{71,55-r,34-r*.65,true,true},{28,55+r,34-r*.65,true,true},
             {94,55+r,34+r*.65,true,true},{0,55-r,34+r*.65,true,true}}};
}
void recognition() {
    lume::Frames frames;
    int actions{};
    for (int i=0;i<24;++i) {
        auto p=pose(i<=10?12.+i:32.-i);
        std::rotate(p.begin(),p.begin()+i%4,p.end());
        if (auto e=frames.Add(4,USHORT(65300+100*i),p,false,10*i)) {
            require(*e==Event::Spread && i>=3 && i<=10);
            ++actions;
        }
    }
    require(actions==1);
    auto partial=pose(15);
    partial[0].down=false;
    require(!frames.Add(4,2200,partial,false,240));
    for (int i=0;i<10;++i) require(!frames.Add(4,USHORT(2300+i*100),pose(22.-i),false,250+i*10));
    for (auto& finger:partial) finger.down=false;
    require(!frames.Add(4,3300,partial,false,350));
    for (int i=0;i<10;++i) {
        if (auto action=frames.Add(4,USHORT(3400+i*100),pose(22.-i),false,360+i*10)) {
            require(*action==Event::Pinch);
            ++actions;
        }
    }
    require(actions==2);

    // 触点初次落下还没有获得手指置信度时，不应锁住随后可信的一整次操作。
    lume::Frames lateConfidence;
    int accepted=0;
    for (int i=0;i<12;++i) {
        auto p=pose(12.+i);
        p[1].confident=i>=2;
        if (lateConfidence.Add(4,USHORT(i*100),p,false,i*10)==Event::Spread) ++accepted;
    }
    require(accepted==1);

    // 轻微抖动、四指平移、旋转、单指拖动、手掌、按下按钮、增减手指与错帧均应静默。
    for (int caseId=0;caseId<13;++caseId) {
        lume::Frames quiet;
        for (int i=0;i<15;++i) {
            auto p=pose(caseId<4?13.:13.+i);
            if (caseId==0) p=pose(15.+std::sin(i)*.55);
            if (caseId==1) for (auto& f:p) {f.x+=i;f.y+=i*.8;}
            if (caseId==2) for (auto& f:p) {
                const auto x=f.x-55,y=f.y-34;
                f.x=55+x*std::cos(i*.08)-y*std::sin(i*.08);
                f.y=34+x*std::sin(i*.08)+y*std::cos(i*.08);
            }
            if (caseId==3) p[2].x+=i*2;
            if (caseId==4 && i==1) p[1].confident=false;
            if (caseId==5) p[1].id=p[0].id;
            if (caseId==6 && i>1) p[1].id=42;
            if (caseId==7) p[1].down=false;
            if (caseId==8) {
                std::array<lume::Contact,5> five;
                std::copy(p.begin(),p.end(),five.begin());five[4]={123,25,35,true,true};
                require(!quiet.Add(5,USHORT(i*100),five,false,10*i));
                continue;
            }
            if (caseId==9) {
                require(!quiet.Add(4,USHORT(i*100),{p.data(),2},false,10*i));
                require(!quiet.Add(0,USHORT(i*100+1),{p.data()+2,2},false,10*i));
                continue;
            }
            const auto scan=USHORT(caseId==10?0:i*100);
            require(!quiet.Add(4,scan,p,caseId==11,caseId==12?i*250:i*10));
        }
    }
}

void append(int i,bool pinch=false,bool click=false) {
    const auto p=pose(pinch?23.-i:12.+i);
    for (int first=0;first<4;first+=slots) {
        auto& r=packet.data[packet.count++];
        r={};
        r.count=first?0:4;r.scan=USHORT(100*i);r.button=click;
        for (int n=0;n<slots && first+n<4;++n) {
            const auto& q=p[first+n];
            r.fingers[n]={USHORT(std::lround(q.x*10)),USHORT(std::lround(q.y*10)),UCHAR(q.id),3};
        }
    }
}
void decoding() {
    for (const auto n:std::array<USHORT,4>{1,2,4,5}) {
        slots=n;
        for (int mode=0;mode<6;++mode) {
            lume::Device device;
            require(device.Open(pad));
            packet={};
            for (int i=0;i<11;++i) append(i,mode==1,mode==2);
            int count=0;
            for (DWORD k=0;k<packet.count;++k) {
                auto& report=packet.data[k];
                if (mode==3) report.fingers[0].flags=1;
                if (mode==4) report.report=4;
                if (mode==5) report.fingers[0].y=1800;
                const auto action=device.Feed(reinterpret_cast<BYTE*>(&report),k*3);
                if (action) {++count;require(*action==(mode==1?Event::Pinch:Event::Spread));}
            }
            require(count==(mode<=1?1:0));
        }
    }
    // 验证超过 5 触点槽的精准触控板与超过 16 位上限的 32 位扫描时间。
    {
        slots=10;
        lume::Device device;
        require(device.Open(pad));
        packet={};
        for (int i=0;i<11;++i) append(i);
        int count=0;
        for (DWORD k=0;k<packet.count;++k) {
            auto& report=packet.data[k];
            report.scan+=0x20000u;
            const auto action=device.Feed(reinterpret_cast<BYTE*>(&report),k*3);
            if (action) {++count;require(*action==Event::Spread);}
        }
        require(count==1);
    }
    slots=2;
}

HWND registered() {
    const auto active=lume::enumerate<RAWINPUTDEVICE>(GetRegisteredRawInputDevices);
    require(active && active->size()<=1);
    if (active->empty()) return nullptr;
    const auto& r=active->front();
    // 部分系统枚举注册项时不回显设备变化通知位，单独检查注册请求。
    require(r.usUsagePage==13 && r.usUsage==5 && (r.dwFlags&RIDEV_INPUTSINK));
    return r.hwndTarget;
}
void lifecycle(HWND receiver) {
    Service service;
    require(service.State()==Status::Off && !service.Current(0));
    require(!service.Start(nullptr,notice) && service.State()==Status::Error && !registered());
    failList=true;
    require(!service.Start(receiver,notice) && service.State()==Status::Error && !registered());
    failList=false;
    require(service.Start(receiver,notice) && service.State()==Status::NoDevice);
    const HWND sink=registered();
    require(sink && sink!=receiver && service.Start(receiver,notice) && registered()==sink);
    require(lastRegistration.hwndTarget==sink && lastRegistration.dwFlags==(RIDEV_INPUTSINK|RIDEV_DEVNOTIFY));
    Service other;
    require(!other.Start(receiver,notice) && registered()==sink);
    MSG msg{};
    const auto read=[&]{return PeekMessageW(&msg,receiver,notice,notice,PM_REMOVE)!=FALSE;};
    auto event=[&](Event e) {
        require(read() && msg.wParam==WPARAM(e) && service.Current(msg.lParam));
        require(!read());
        return msg.lParam;
    };
    auto change=[&](WPARAM what,HANDLE h){SendMessageW(sink,WM_INPUT_DEVICE_CHANGE,what,reinterpret_cast<LPARAM>(h));};
    change(GIDC_ARRIVAL,reinterpret_cast<HANDLE>(UINT_PTR(88)));
    require(!read() && service.State()==Status::NoDevice);
    maximum=3;
    change(GIDC_ARRIVAL,pad);
    require(service.State()==Status::Unsupported);
    const auto unsupported=event(Event::Changed);
    maximum=5;
    change(GIDC_ARRIVAL,pad);
    require(service.State()==Status::Ready && !service.Current(unsupported));
    event(Event::Changed);
    auto dispatch=[&]{SendMessageW(sink,WM_INPUT,RIM_INPUTSINK,reinterpret_cast<LPARAM>(&packet));};
    packet={};
    for (int i=0;i<11;++i) append(i);
    packet.header.dwSize=offsetof(Packet,data)+packet.count*sizeof(Report);
    ++packet.count;dispatch();require(!read()); // 报告数量超过实际缓冲区。
    --packet.count;dispatch();
    const auto gesture=event(Event::Spread);
    dispatch();require(!read());
    // 同一个接收窗口继续处理小包。完全松开后，逐帧收拢只触发一次。
    packet={};packet.count=1;
    packet.header.dwSize=offsetof(Packet,data)+sizeof(Report);
    dispatch();
    for (int i=0;i<11;++i) {
        packet={};
        append(i,true);
        packet.header.dwSize=offsetof(Packet,data)+packet.count*sizeof(Report);
        dispatch();
    }
    event(Event::Pinch);
    change(GIDC_ARRIVAL,secondPad);
    require(service.State()==Status::Ready);
    event(Event::Changed);
    packet={};
    for (int i=0;i<11;++i) append(i);
    packet.header.dwSize=offsetof(Packet,data)+packet.count*sizeof(Report);
    packet.header.hDevice=secondPad;
    dispatch();
    const auto secondGesture=event(Event::Spread);
    change(GIDC_REMOVAL,secondPad);
    require(!service.Current(secondGesture) && service.State()==Status::Ready);
    event(Event::Changed);
    change(GIDC_REMOVAL,pad);
    require(!service.Current(gesture) && service.State()==Status::NoDevice);
    const auto token=event(Event::Changed);
    service.Stop();service.Stop();
    require(!service.Current(token) && !registered() && !IsWindow(sink));
    const auto before=GetGuiResources(GetCurrentProcess(),GR_USEROBJECTS);
    present=true;
    for (int i=0;i<40;++i) {
        Service temporary;
        require(temporary.Start(receiver,notice) && temporary.State()==Status::Ready);
    }
    require(!registered() && GetGuiResources(GetCurrentProcess(),GR_USEROBJECTS)==before);
    require(service.Start(receiver,notice) && !service.Current(token));
    require(DestroyWindow(registered()) && !registered() && service.State()==Status::Error);
    event(Event::Changed);
    require(service.Start(receiver,notice) && service.State()==Status::Ready);
    // 同进程另一处接管输入时，停止服务不能误撤销新接收方。
    RAWINPUTDEVICE replacement{13,5,RIDEV_INPUTSINK|RIDEV_DEVNOTIFY,receiver};
    require(RegisterRawInputDevices(&replacement,1,sizeof(replacement))!=FALSE);
    require(!service.Start(receiver,notice) && service.State()==Status::Error);
    service.Stop();
    require(registered()==receiver);
    replacement={13,5,RIDEV_REMOVE,nullptr};
    require(RegisterRawInputDevices(&replacement,1,sizeof(replacement)) && !registered());
}
} // namespace fixture

int main() {
    try {fixture::recognition();fixture::decoding();}
    catch (const std::exception& e) {std::fprintf(stderr,"%s\n",e.what());return 1;}
    const auto original=GetThreadDesktop(GetCurrentThreadId());
    const auto name=L"Lume.Touchpad.Test."+std::to_wstring(GetCurrentProcessId());
    const auto desktop=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
    if (!desktop || !SetThreadDesktop(desktop)) {
        if (desktop) CloseDesktop(desktop);
        std::puts("识别测试通过，当前系统无法创建私有桌面，跳过消息测试。");
        return 77;
    }
    const auto receiver=CreateWindowExW(0,L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,GetModuleHandleW(nullptr),nullptr);
    int result{};
    try {fixture::require(receiver!=nullptr);fixture::lifecycle(receiver);}
    catch (const std::exception& e) {std::fprintf(stderr,"%s\n",e.what());result=1;}
    DestroyWindow(receiver);
    SetThreadDesktop(original);
    CloseDesktop(desktop);
    if (!result) std::puts("已验证四指开合、噪声过滤、混合报告、热插拔、消息隔离与资源回收。");
    return result;
}
