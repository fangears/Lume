#include "TouchpadGesture.h"
#include <hidsdi.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace lume {
namespace {
using Event=TouchpadGesture::Event;
using Status=TouchpadGesture::Status;
constexpr USAGE digitizer=0x0d,touchpad=0x05;
constexpr size_t maximumContacts=16;

struct Contact {
    ULONG id{};
    double x{},y{}; // 毫米
    bool down{},confident{};
};

struct Pose {
    std::array<Contact,4> fingers{};
    double x{},y{},radius{};
    void Measure() {
        std::ranges::sort(fingers,{},&Contact::id);
        for (const auto& p:fingers) {x+=p.x/4;y+=p.y/4;}
        for (const auto& p:fingers) radius+=((p.x-x)*(p.x-x)+(p.y-y)*(p.y-y))/4;
        radius=std::sqrt(radius);
    }
};

// 每台设备单独识别。只保留起始四指位置与当前未完成的报告，不保存输入轨迹。
class Motion {
    Pose start_;
    bool tracking_{},locked_{};
    USHORT scan_{};
    unsigned elapsed_{};
    std::optional<Event> pending_;
public:
    void Interrupt() {tracking_=false;pending_.reset();}
    std::optional<Event> Frame(std::span<const Contact> points,USHORT scan,bool click) {
        Pose current;
        unsigned count=0;
        bool confident=true;
        for (const auto& p:points) {
            if (!p.down) continue;
            confident&=p.confident;
            if (click || count==4) locked_=true;
            if (count<4) current.fingers[count]=p;
            ++count;
        }
        // 抬起一根手指再按下不能重复触发。完整松开以后才解除本轮锁定。
        if (!count) {*this={};return {};}
        // 有些设备先上报接触，再确认是手指。只在已开始的手势失去置信度时锁定。
        if (tracking_ && !confident) locked_=true;
        if (locked_ || count!=4 || !confident) {Interrupt();return {};}
        current.Measure();
        for (size_t i=0;i<4;++i) {
            const auto id=current.fingers[i].id;
            if ((i && id==current.fingers[i-1].id) || (tracking_ && id!=start_.fingers[i].id)) {
                locked_=true;
                return {};
            }
        }
        // 扫描时钟的单位为 0.1 毫秒，16 位计数自然回绕。忽略重复帧和长间断。
        const auto delta=static_cast<USHORT>(scan-scan_);
        scan_=scan;
        if (!tracking_ || delta>2000 || elapsed_>13000) {
            start_=current;
            tracking_=true;
            elapsed_=0;
            pending_.reset();
            return {};
        }
        if (!delta) return {};
        elapsed_+=delta;
        const double change=current.radius-start_.radius;
        const double drift=std::hypot(current.x-start_.x,current.y-start_.y);
        if (drift>std::max(10.,std::abs(change)*1.6)) {locked_=true;return {};}
        if (std::abs(change)<std::clamp(start_.radius*.20,4.,7.) || drift>std::abs(change)*1.35+1.) {
            pending_.reset();
            return {};
        }
        // 六对指间距至少有四对一起变化，排除单指拖动、整体平移与旋转。
        auto distance=[](const Contact& a,const Contact& b){return std::hypot(a.x-b.x,a.y-b.y);};
        int consistent=0;
        for (size_t i=0;i<4;++i) for (size_t j=0;j<i;++j) {
            const double d=distance(current.fingers[i],current.fingers[j])-
                           distance(start_.fingers[i],start_.fingers[j]);
            if (change>0?d>1.5:d< -1.5) ++consistent;
        }
        if (consistent<4) {pending_.reset();return {};}
        const auto action=change>0?Event::Spread:Event::Pinch;
        if (pending_!=action || elapsed_<240) {pending_=action;return {};}
        locked_=true;
        return action;
    }
};

// 完整报告和混合报告共用入口。混合模式仅首包携带总数，续包扫描时间必须一致。
class Frames {
    Motion motion_;
    std::array<Contact,maximumContacts> contacts_{};
    size_t have_{},total_{};
    USHORT scan_{};
    ULONGLONG last_{};
    bool click_{};
public:
    void Interrupt() {have_=total_=0;motion_.Interrupt();}
    size_t Needed() const {return total_-have_;}
    std::optional<Event> Add(ULONG total,USHORT scan,std::span<const Contact> slots,bool click,ULONGLONG now) {
        if (now-last_>200) Interrupt();
        last_=now;
        if (total>maximumContacts || slots.empty()) {Interrupt();return {};}
        if (total) {
            if (total_) Interrupt();
            total_=total;
            scan_=scan;
            click_=false;
        } else if (!total_) {
            if (std::ranges::any_of(slots,&Contact::down)) {Interrupt();return {};}
            return motion_.Frame({},scan,click);
        }
        if (scan!=scan_) {Interrupt();return {};}
        click_|=click;
        const size_t n=std::min(total_-have_,slots.size());
        std::copy_n(slots.begin(),n,contacts_.begin()+have_);
        have_+=n;
        if (have_<total_) return {};
        const auto result=motion_.Frame({contacts_.data(),total_},scan,click_);
        have_=total_=0;
        return result;
    }
};

constexpr USHORT absent=0xffff;
constexpr ULONG missing=0xffffffffu;
template<class Cap> USHORT indexOf(const Cap& c,USAGE page,USAGE usage) {
    if (c.UsagePage!=page || c.IsAlias) return absent;
    if (!c.IsRange) return c.NotRange.Usage==usage?c.NotRange.DataIndex:absent;
    if (usage<c.Range.UsageMin || usage>c.Range.UsageMax) return absent;
    const int index=c.Range.DataIndexMin+(usage-c.Range.UsageMin);
    return index<=c.Range.DataIndexMax?static_cast<USHORT>(index):absent;
}

struct Axis {
    USHORT index{absent},bits{};
    LONG low{},high{};
    double unit{};
    bool Configure(const HIDP_VALUE_CAPS& c,USAGE usage) {
        index=indexOf(c,1,usage);
        low=c.LogicalMin;high=c.LogicalMax;bits=c.BitSize;
        if (low>=high || !bits || bits>32) return false;
        // 物理单位可为厘米或英寸。缺少有效标定时按常见触控板尺寸归一化。
        int exponent=c.UnitsExp&15;
        if (exponent>=8) exponent-=16;
        const double scale=c.Units==0x11?10.:c.Units==0x13?25.4:0.;
        double size=(double(c.PhysicalMax)-c.PhysicalMin)*scale*std::pow(10.,exponent);
        if (size<10 || size>400) size=usage==0x30?110.:65.;
        unit=size/(double(high)-low);
        return true;
    }
    bool Read(ULONG raw,bool has,double& mm) const {
        if (!has) return false;
        long long value=raw;
        if (low<0 && (raw&(1u<<(bits-1)))) value-=1ll<<bits;
        if (value<low || value>high) return false;
        mm=(value-low)*unit;
        return true;
    }
};

// 按设备报告描述符建立索引，不假定触点的字节布局或标识符范围。
struct Format {
    struct Finger {
        USHORT id{absent},tip{absent},confidence{absent};
        Axis x,y;
    };
    std::array<Finger,maximumContacts> fingers{};
    size_t slots{};
    UCHAR report{};
    USHORT count{absent},scan{absent};
    std::array<USHORT,3> buttons{absent,absent,absent};
    std::vector<ULONG> values;
    std::vector<uint8_t> present,isButton;
    Frames frames;

    bool Configure(std::span<const HIDP_VALUE_CAPS> fields,std::span<const HIDP_BUTTON_CAPS> switches,
                   USHORT indices) {
        const auto first=std::ranges::find_if(fields,[](const auto& c){return indexOf(c,digitizer,0x54)!=absent;});
        if (first==fields.end() || first->LogicalMax<4 || !indices) return false;
        report=first->ReportID;
        count=indexOf(*first,digitizer,0x54);
        auto flag=[&](USHORT link,USAGE page,USAGE usage) {
            for (const auto& c:switches) if (c.ReportID==report && c.LinkCollection==link) {
                const auto index=indexOf(c,page,usage);
                if (index!=absent) return index;
            }
            for (const auto& c:fields) if (c.ReportID==report && c.LinkCollection==link) {
                const auto index=indexOf(c,page,usage);
                if (index!=absent) return index;
            }
            return absent;
        };
        for (const auto& c:fields) {
            if (c.ReportID!=report) continue;
            if (indexOf(c,digitizer,0x56)!=absent) scan=indexOf(c,digitizer,0x56);
            const auto id=indexOf(c,digitizer,0x51);
            if (id==absent) continue;
            if (slots==fingers.size() || id>=indices) return false;
            auto& f=fingers[slots++];
            f.id=id;
            f.tip=flag(c.LinkCollection,digitizer,0x42);
            f.confidence=flag(c.LinkCollection,digitizer,0x47);
            for (const auto& axis:fields) {
                if (axis.ReportID!=report || axis.LinkCollection!=c.LinkCollection) continue;
                if (indexOf(axis,1,0x30)!=absent && !f.x.Configure(axis,0x30)) return false;
                if (indexOf(axis,1,0x31)!=absent && !f.y.Configure(axis,0x31)) return false;
            }
            if (std::max({f.tip,f.confidence,f.x.index,f.y.index})>=indices) return false;
        }
        if (!slots || count>=indices || scan>=indices) return false;
        for (USHORT i=0;i<buttons.size();++i) buttons[i]=flag(first->LinkCollection,9,USHORT(i+1));
        std::sort(fingers.begin(),fingers.begin()+slots,[](const auto& a,const auto& b){return a.id<b.id;});
        values.resize(indices);
        present.resize(indices);
        isButton.assign(indices,0);
        for (const auto& c:switches) {
            if (c.ReportID!=report) continue;
            const auto firstIdx=c.IsRange?c.Range.DataIndexMin:c.NotRange.DataIndex;
            const auto lastIdx=c.IsRange?c.Range.DataIndexMax:c.NotRange.DataIndex;
            for (USHORT idx=firstIdx;idx<=lastIdx && idx<indices;++idx) isButton[idx]=1;
        }
        return true;
    }

    std::optional<Event> Decode(std::span<const HIDP_DATA> data,ULONGLONG now) {
        std::ranges::fill(present,uint8_t{0});
        for (const auto& d:data) if (d.DataIndex<values.size()) {
            present[d.DataIndex]=1;
            values[d.DataIndex]=isButton[d.DataIndex]?(d.On?1u:0u):d.RawValue;
        }
        auto bit=[&](USHORT i) {return i<values.size() && present[i] && (values[i]&1);};
        if (!present[count] || !present[scan]) {frames.Interrupt();return {};}
        const ULONG total=values[count],time=values[scan];
        if (total>maximumContacts) {frames.Interrupt();return {};}
        const size_t need=total?total:frames.Needed();
        const size_t n=need?std::min(slots,need):slots;
        std::array<Contact,maximumContacts> points{};
        for (size_t i=0;i<n;++i) {
            const auto& f=fingers[i];
            auto& p=points[i];
            p.down=bit(f.tip);
            if (!p.down) continue;
            p.confident=bit(f.confidence);
            p.id=values[f.id];
            if (!present[f.id] || !f.x.Read(values[f.x.index],present[f.x.index]!=0,p.x) ||
                !f.y.Read(values[f.y.index],present[f.y.index]!=0,p.y)) {
                frames.Interrupt();
                return {};
            }
        }
        return frames.Add(total,USHORT(time),{points.data(),n},std::ranges::any_of(buttons,bit),now);
    }
};

struct Device {
    std::vector<BYTE> description;
    std::vector<HIDP_DATA> data;
    USHORT bytes{};
    Format format;
    PHIDP_PREPARSED_DATA Descriptor() {return reinterpret_cast<PHIDP_PREPARSED_DATA>(description.data());}
    bool Open(HANDLE h) {
        UINT size{};
        if (GetRawInputDeviceInfoW(h,RIDI_PREPARSEDDATA,nullptr,&size)!=0 || !size || size>1024*1024) return false;
        description.resize(size);
        if (GetRawInputDeviceInfoW(h,RIDI_PREPARSEDDATA,description.data(),&size)!=description.size()) return false;
        HIDP_CAPS caps{};
        if (HidP_GetCaps(Descriptor(),&caps)!=HIDP_STATUS_SUCCESS || caps.UsagePage!=digitizer ||
            caps.Usage!=touchpad || !caps.InputReportByteLength || !caps.NumberInputValueCaps) return false;
        USHORT valueCount=caps.NumberInputValueCaps,buttonCount=caps.NumberInputButtonCaps;
        std::vector<HIDP_VALUE_CAPS> fields(valueCount);
        std::vector<HIDP_BUTTON_CAPS> buttons(buttonCount);
        if (HidP_GetValueCaps(HidP_Input,fields.data(),&valueCount,Descriptor())!=HIDP_STATUS_SUCCESS ||
            (!buttons.empty() && HidP_GetButtonCaps(HidP_Input,buttons.data(),&buttonCount,
                                                   Descriptor())!=HIDP_STATUS_SUCCESS)) return false;
        fields.resize(valueCount);
        buttons.resize(buttonCount);
        const auto limit=HidP_MaxDataListLength(HidP_Input,Descriptor());
        if (!limit || limit>65536 || !format.Configure(fields,buttons,caps.NumberInputDataIndices)) return false;
        data.resize(limit);
        bytes=caps.InputReportByteLength;
        return true;
    }
    std::optional<Event> Feed(BYTE* report,ULONGLONG now) {
        if (report[0]!=format.report) return {};
        auto n=static_cast<ULONG>(data.size());
        if (HidP_GetData(HidP_Input,data.data(),&n,Descriptor(),reinterpret_cast<PCHAR>(report),bytes)
            !=HIDP_STATUS_SUCCESS || n>data.size()) {
            format.frames.Interrupt();
            return {};
        }
        return format.Decode({data.data(),n},now);
    }
};

template<class T> std::optional<std::vector<T>> enumerate(auto read) {
    std::vector<T> entries(16);
    for (int attempt=0;attempt<3;++attempt) {
        auto capacity=static_cast<UINT>(entries.size());
        const auto n=read(entries.data(),&capacity,sizeof(T));
        if (n<=entries.size()) {entries.resize(n);return entries;}
        if (GetLastError()!=ERROR_INSUFFICIENT_BUFFER || capacity>65536) break;
        entries.resize(capacity);
    }
    return {};
}

// 同一进程内每种原始输入仅能指定一个接收窗口。既不覆盖别人，也不撤销别人的注册。
bool registration(HWND expected) noexcept {
    auto matches=[&](std::span<const RAWINPUTDEVICE> devices) {
        for (const auto& r:devices) {
            if (r.usUsagePage!=digitizer || (r.usUsage!=touchpad && r.usUsage!=0)) continue;
            return expected && r.usUsage==touchpad && r.hwndTarget==expected;
        }
        return !expected;
    };
    // 关闭服务时不依赖堆分配。仅进程内已有大量注册项时才扩容。
    RAWINPUTDEVICE entries[16];
    UINT size=static_cast<UINT>(std::size(entries));
    const auto n=GetRegisteredRawInputDevices(entries,&size,sizeof(RAWINPUTDEVICE));
    if (n<=std::size(entries)) return matches({entries,n});
    if (GetLastError()!=ERROR_INSUFFICIENT_BUFFER) return false;
    try {
        const auto list=enumerate<RAWINPUTDEVICE>(GetRegisteredRawInputDevices);
        return list && matches(*list);
    } catch (const std::bad_alloc&) {return false;}
}

LPARAM nextToken() {
    static std::atomic<ULONG_PTR> serial{};
    return static_cast<LPARAM>(++serial);
}
} // namespace

struct TouchpadGesture::Listener {
    HWND target{},sink{};
    UINT message{};
    LPARAM token{nextToken()};
    Status status{Status::NoDevice};
    bool registered{};
    std::unordered_map<HANDLE,Device> devices;

    void Unregister() noexcept {
        if (!registered) return;
        registered=false;
        if (registration(sink)) {
            const RAWINPUTDEVICE remove{digitizer,touchpad,RIDEV_REMOVE,nullptr};
            RegisterRawInputDevices(&remove,1,sizeof(remove));
        }
    }
    ~Listener() {
        if (!sink) return;
        Unregister();
        DestroyWindow(sink);
    }

    void Post(Event event) const {
        if (GetWindowThreadProcessId(target,nullptr)==GetCurrentThreadId())
            PostMessageW(target,message,static_cast<WPARAM>(event),token);
    }
    void Update(bool notify=true) {
        const auto loaded=std::ranges::any_of(devices,[](const auto& entry){return entry.second.bytes!=0;});
        status=loaded?Status::Ready:devices.empty()?Status::NoDevice:Status::Unsupported;
        // 拔掉一块触控板后，另一块可能仍可用。旧设备的排队手势也必须过期。
        if (notify) {token=nextToken();Post(Event::Changed);}
    }
    bool Attach(HANDLE h) {
        const auto old=devices.find(h);
        if (old!=devices.end() && old->second.bytes) return false;
        RID_DEVICE_INFO info{};
        UINT size=info.cbSize=sizeof(info);
        if (GetRawInputDeviceInfoW(h,RIDI_DEVICEINFO,&info,&size)==UINT(-1) || info.dwType!=RIM_TYPEHID ||
            info.hid.usUsagePage!=digitizer || info.hid.usUsage!=touchpad) return false;
        Device device;
        if (!device.Open(h)) {
            if (old!=devices.end()) return false;
            device={};
        }
        devices.insert_or_assign(h,std::move(device));
        return true;
    }
    void Input(HRAWINPUT input) {
        alignas(RAWINPUT) BYTE local[512];
        BYTE* raw=local;
        UINT size=sizeof(local);
        auto bytes=GetRawInputData(input,RID_INPUT,raw,&size,sizeof(RAWINPUTHEADER));
        std::vector<BYTE> batch;
        if (bytes==UINT(-1) && GetLastError()==ERROR_INSUFFICIENT_BUFFER) {
            if (GetRawInputData(input,RID_INPUT,nullptr,&size,sizeof(RAWINPUTHEADER))!=0 ||
                size<=sizeof(local) || size>1024*1024) return;
            batch.resize(size);
            raw=batch.data();
            bytes=GetRawInputData(input,RID_INPUT,raw,&size,sizeof(RAWINPUTHEADER));
        }
        constexpr auto offset=offsetof(RAWINPUT,data.hid.bRawData);
        if (bytes==UINT(-1) || bytes>size || bytes<offset) return;
        auto& packet=*reinterpret_cast<RAWINPUT*>(raw);
        const auto h=packet.header.hDevice;
        if (packet.header.dwType!=RIM_TYPEHID || !h || packet.header.dwSize!=bytes) return;
        auto it=devices.find(h);
        if (it==devices.end()) {
            if (!Attach(h)) return;
            Update();
            it=devices.find(h);
        }
        auto& device=it->second;
        auto& hid=packet.data.hid;
        if (!device.bytes || hid.dwSizeHid!=device.bytes || !hid.dwCount ||
            hid.dwCount>(bytes-offset)/device.bytes) {
            device.format.frames.Interrupt();
            return;
        }
        const auto now=GetTickCount64();
        for (DWORD i=0;i<hid.dwCount;++i) {
            if (const auto event=device.Feed(raw+offset+size_t(i)*device.bytes,now)) Post(*event);
        }
    }

    static LRESULT CALLBACK Procedure(HWND h,UINT message,WPARAM w,LPARAM l) {
        if (message==WM_NCCREATE) {
            const auto cs=reinterpret_cast<const CREATESTRUCTW*>(l);
            SetWindowLongPtrW(h,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        }
        const auto self=reinterpret_cast<Listener*>(GetWindowLongPtrW(h,GWLP_USERDATA));
        if (self) {
            try {
                if (message==WM_INPUT) self->Input(reinterpret_cast<HRAWINPUT>(l));
                else if (message==WM_INPUT_DEVICE_CHANGE) {
                    const auto handle=reinterpret_cast<HANDLE>(l);
                    if ((w==GIDC_ARRIVAL && self->Attach(handle)) ||
                        (w==GIDC_REMOVAL && self->devices.erase(handle))) self->Update();
                } else if (message==WM_DESTROY && self->registered) {
                    self->Unregister();
                    self->token=nextToken();
                    self->status=Status::Error;
                    self->Post(Event::Changed);
                } else if (message==WM_NCDESTROY) {
                    SetWindowLongPtrW(h,GWLP_USERDATA,0);
                    self->sink=nullptr;
                }
            } catch (const std::bad_alloc&) {
                self->token=nextToken();
                self->status=Status::Error;
                self->Post(Event::Changed);
            }
        }
        // 前台原始输入必须交回默认窗口过程清理。
        return DefWindowProcW(h,message,w,l);
    }

    bool Open(HWND destination,UINT notification) {
        if (!registration(nullptr)) return false;
        target=destination;
        message=notification;
        WNDCLASSW wc{};
        wc.hInstance=GetModuleHandleW(nullptr);
        wc.lpfnWndProc=Procedure;
        wc.lpszClassName=L"Lume.Touchpad.Gestures";
        if (!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
        sink=CreateWindowExW(0,wc.lpszClassName,L"",0,0,0,0,0,HWND_MESSAGE,nullptr,wc.hInstance,this);
        if (!sink) return false;
        const RAWINPUTDEVICE raw{digitizer,touchpad,RIDEV_INPUTSINK|RIDEV_DEVNOTIFY,sink};
        if (!RegisterRawInputDevices(&raw,1,sizeof(raw))) return false;
        registered=true;
        const auto inputs=enumerate<RAWINPUTDEVICELIST>(GetRawInputDeviceList);
        if (!inputs) return false;
        for (const auto& input:*inputs) if (input.dwType==RIM_TYPEHID) Attach(input.hDevice);
        Update(false);
        return true;
    }
};

TouchpadGesture::TouchpadGesture() noexcept=default;
TouchpadGesture::~TouchpadGesture()=default;

bool TouchpadGesture::Start(HWND target,UINT message) noexcept {
    const bool valid=target && message && GetWindowThreadProcessId(target,nullptr)==GetCurrentThreadId();
    if (valid && listener_ && listener_->sink && listener_->target==target && listener_->message==message &&
        listener_->status!=Status::Error && registration(listener_->sink)) return true;
    Stop();
    state_=Status::Error;
    if (!valid) return false;
    try {
        auto listener=std::make_unique<Listener>();
        if (!listener->Open(target,message)) return false;
        listener_=std::move(listener);
        return true;
    } catch (const std::bad_alloc&) {return false;}
}

void TouchpadGesture::Stop() noexcept {
    listener_.reset();
    state_=Status::Off;
}

TouchpadGesture::Status TouchpadGesture::State() const noexcept {
    return listener_?listener_->status:state_;
}

bool TouchpadGesture::Current(LPARAM token) const noexcept {
    return listener_ && listener_->token==token;
}
} // namespace lume
