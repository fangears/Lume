#include "Genie.h"

namespace lume {
namespace {
constexpr LONG maxSpan=32767;
bool bounded(RECT r) {
    // 先限定坐标再做减法，损坏的应用还原矩形不可导致溢出或跨越整个虚拟屏幕。
    return r.left>=-1000000 && r.top>=-1000000 && r.right<=1000000 && r.bottom<=1000000 &&
           r.right>r.left && r.bottom>r.top && r.right-r.left<=maxSpan && r.bottom-r.top<=maxSpan;
}
LONG width(RECT r) {return r.right-r.left;}
LONG height(RECT r) {return r.bottom-r.top;}
double smooth(double t) {
    t=std::clamp(t,0.,1.);
    return t*t*(3.-2.*t);
}
LONG mix(LONG a,LONG b,double t) {return std::lround(std::lerp(double(a),double(b),t));}
struct Edge {LONG x1,x2,y;};

bool allowed() {
    BOOL effects=FALSE;
    ANIMATIONINFO windows{sizeof(windows)};
    return !GetSystemMetrics(SM_REMOTESESSION) &&
           SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&effects,0) && effects &&
           SystemParametersInfoW(SPI_GETANIMATION,sizeof(windows),&windows,0) && windows.iMinAnimate;
}
bool usable(RECT r) {return bounded(r) && width(r)>=64 && height(r)>=48;}

LRESULT CALLBACK overlay(HWND hwnd,UINT msg,WPARAM w,LPARAM l) {
    if (msg==WM_NCHITTEST) return HTTRANSPARENT;
    if (msg==WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (msg==WM_ERASEBKGND) return 1;
    return DefWindowProcW(hwnd,msg,w,l);
}

HWND makeHost(RECT bounds) {
    constexpr auto name=L"Lume.Genie";
    const auto instance=GetModuleHandleW(nullptr);
    WNDCLASSW cls{};
    cls.hInstance=instance;
    cls.lpszClassName=name;
    cls.lpfnWndProc=overlay;
    if (!RegisterClassW(&cls) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return nullptr;
    return CreateWindowExW(WS_EX_TOPMOST|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW|WS_EX_TRANSPARENT|
        WS_EX_NOREDIRECTIONBITMAP,name,L"",WS_POPUP|WS_DISABLED,bounds.left,bounds.top,
        width(bounds),height(bounds),nullptr,nullptr,instance,nullptr);
}
}

Genie::Frame Genie::Sample(RECT from,RECT target,RECT source,double progress,int strips) {
    Frame frame;
    if (!bounded(from) || !bounded(target) || !bounded(source) || source.left<0 || source.top<0 ||
        !std::isfinite(progress) || strips<1) return frame;
    const double t=std::clamp(progress,0.,1.);
    // 靠近图标的一端先加速收窄，远端稍后跟随。跨屏向上收起时上下对调。
    const bool down=target.top+target.bottom>=from.top+from.bottom;
    const double lead=smooth(t/.54),trail=smooth((t-.12)/.88);
    // 先把下沿收窄，再进入图标区域，避免掠过相邻图标。
    const double approach=smooth(t/.76),follow=smooth((t-.055)/.945);
    const double first=down?follow:approach,last=down?approach:follow;
    const auto top=mix(from.top,target.top,first);
    const auto bottom=std::max(top+1,mix(from.bottom,target.bottom,last));
    const auto count=std::min({strips,maxStrips,int(height(source)),int(bottom-top)});
    frame.count=count;
    frame.points=4*count+2;
    frame.opacity=static_cast<BYTE>(std::lround(255.*(1.-smooth((t-.865)/.135))));
    // 靠近落点的内容纵向也压缩。映射的导数始终为正，文字和图像不会翻折。
    const auto stretch=.82*(last-first);
    auto pull=[&](double u) {return std::lerp(trail,lead,smooth((down?u:1.-u)/.86));};
    auto travel=[&](double u) {return u+stretch*u*(1.-u)*(1.+u-u*u);};
    auto edge=[&](double u) {
        const auto q=pull(u);
        return Edge{mix(from.left,target.left,q),mix(from.right,target.right,q),mix(top,bottom,travel(u))};
    };
    auto vertex=[&](int index,const Edge& e) {
        frame.outline[index]={e.x1,e.y};
        frame.outline[frame.points-1-index]={e.x2,e.y};
    };
    Edge a=edge(0.);
    vertex(0,a);
    LONG y=source.top;
    // 按位移较大一侧的轮廓弧长分配条带。弯曲处使用更密的采样，平直的细尾不浪费合成资源。
    constexpr int resolution=4*maxStrips;
    std::array<double,resolution+1> length{};
    const auto reach=std::max(std::abs(from.left-target.left),std::abs(from.right-target.right));
    auto x0=pull(0.),y0=travel(0.);
    for (int j=1;j<=resolution;++j) {
        const double u=double(j)/resolution,x1=pull(u),y1=travel(u);
        const double dx=reach*(x1-x0),dy=(bottom-top)*(y1-y0);
        length[j]=length[j-1]+std::sqrt(dx*dx+dy*dy);
        x0=x1;
        y0=y1;
    }
    int segment=1;
    for (int i=0;i<count;++i) {
        const double distance=length.back()*(i+1)/count;
        while (segment<resolution && length[segment]<distance) ++segment;
        const double local=(distance-length[segment-1])/(length[segment]-length[segment-1]);
        const double fraction=(segment-1+local)/resolution;
        // 相邻条共享边缘，缩到图标时仍至少各占一行。
        const LONG next=std::clamp(mix(source.top,source.bottom,fraction),y+1,source.bottom-(count-i-1));
        const double u=double(next-source.top)/height(source);
        Edge b=edge(u);
        b.y=std::clamp(b.y,a.y+1,bottom-(count-i-1));
        auto mid=edge((double(y-source.top)/height(source)+u)*.5);
        mid.y=std::clamp(mid.y,a.y,b.y);
        vertex(2*i+1,mid);
        vertex(2*i+2,b);
        // 条带完整覆盖两端，外缘交给同一曲线生成的窗口裁剪区，避免阶梯状轮廓。
        const double ratio=double(mid.x2-mid.x1)/width(from);
        const auto opacity=frame.opacity*(1.-.11*(lead-trail)-.22*smooth((.78-ratio)/.69));
        frame.strips[i]={{source.left,y,source.right,next},
                         {std::min(a.x1,b.x1),a.y,std::max(a.x2,b.x2),b.y},
                         static_cast<BYTE>(std::lround(opacity))};
        a=b;
        y=next;
    }
    return frame;
}

bool Genie::Valid() const {
    DWORD owner{};
    return source_ && pid_ && thread_ && GetWindowThreadProcessId(source_,&owner)==thread_ &&
           owner==pid_ && IsWindowVisible(source_) && IsIconic(source_);
}

RECT Genie::Landing(double t) const {
    if (EqualRect(&landing_,&prior_) || t>=.98) return landing_;
    const double p=smooth((t-changedAt_)/std::min(.15,.98-changedAt_));
    return {mix(prior_.left,landing_.left,p),mix(prior_.top,landing_.top,p),
            mix(prior_.right,landing_.right,p),mix(prior_.bottom,landing_.bottom,p)};
}

bool Genie::SetLanding(RECT target) {
    RECT clip{};
    if (!Active() || !bounded(target) || !IntersectRect(&clip,&target,&targetScreen_) ||
        width(clip)<4 || height(clip)<4) return false;
    if (!EqualRect(&clip,&landing_)) {
        prior_=Landing(phase_);
        landing_=clip;
        changedAt_=phase_;
    }
    return true;
}

void Genie::Stop() {
    auto host=host_;
    host_=nullptr;
    source_=nullptr;
    if (host) ShowWindow(host,SW_HIDE);
    for (int i=0;i<registered_;++i) {
        DwmUnregisterThumbnail(thumbs_[i]);
        thumbs_[i]=nullptr;
    }
    registered_=shown_=limit_=0;
    phase_=changedAt_=0.;
    if (host) DestroyWindow(host);
}

bool Genie::Start(HWND source,DWORD pid,RECT frame,RECT target,bool enabled) {
    if (enabled && Active() && source==source_ && pid==pid_ && Valid() && SetLanding(target)) return true;
    Stop();
    if (!enabled || !source || !pid || !bounded(target) || !allowed()) return false;
    DWORD owner{},affinity{},cloaked{};
    thread_=GetWindowThreadProcessId(source,&owner);
    if (!thread_ || owner!=pid || !IsWindowVisible(source) || !IsIconic(source) ||
        GetAncestor(source,GA_ROOT)!=source ||
        (GetWindowDisplayAffinity(source,&affinity) && affinity!=WDA_NONE) ||
        (SUCCEEDED(DwmGetWindowAttribute(source,DWMWA_CLOAKED,&cloaked,sizeof(cloaked))) && cloaked)) return false;
    MONITORINFO screen{sizeof(screen)},dock{sizeof(dock)};
    if (!GetMonitorInfoW(MonitorFromWindow(source,MONITOR_DEFAULTTONEAREST),&screen) ||
        !GetMonitorInfoW(MonitorFromRect(&target,MONITOR_DEFAULTTONULL),&dock) ||
        !IntersectRect(&landing_,&target,&dock.rcMonitor) || width(landing_)<4 || height(landing_)<4) return false;
    targetScreen_=dock.rcMonitor;
    prior_=landing_;
    bool normal=false;
    if (!usable(frame) || !IntersectRect(&frame_,&frame,&screen.rcMonitor) || !usable(frame_)) {
        // 已最小化时普通窗口矩形往往位于屏幕之外。还原位置对普通窗口使用工作区坐标。
        WINDOWPLACEMENT p{sizeof(p)};
        if (!GetWindowPlacement(source,&p)) return false;
        normal=(p.flags&WPF_RESTORETOMAXIMIZED)==0;
        frame=normal?p.rcNormalPosition:screen.rcWork;
        if (!usable(frame)) return false;
        if (normal && !(GetWindowLongPtrW(source,GWL_EXSTYLE)&WS_EX_TOOLWINDOW))
            OffsetRect(&frame,screen.rcWork.left-screen.rcMonitor.left,screen.rcWork.top-screen.rcMonitor.top);
    }
    if (!IntersectRect(&frame_,&frame,&screen.rcMonitor) || !usable(frame_) ||
        !UnionRect(&bounds_,&frame_,&targetScreen_) || !bounded(bounds_)) return false;
    host_=makeHost(bounds_);
    if (!host_) return false;
    source_=source;
    pid_=pid;
    auto fail=[&] {Stop();return false;};
    // 只建立到这一扇窗口的合成关系。对方即便无响应也不请求它重绘或向它同步发送消息。
    const auto began=Clock::now();
    SIZE size{};
    if (FAILED(DwmRegisterThumbnail(host_,source,&thumbs_[0])) || !thumbs_[0]) return fail();
    registered_=1;
    if (FAILED(DwmQueryThumbnailSourceSize(thumbs_[0],&size)) ||
        size.cx<32 || size.cy<24 || size.cx>maxSpan || size.cy>maxSpan) return fail();
    const LONG pad=height(frame)-size.cy;
    if (normal && pad>0 && pad<=32 && width(frame)-size.cx==2*pad) {
        frame.left+=pad;
        frame.right-=pad;
        frame.bottom-=pad;
        if (!IntersectRect(&frame_,&frame,&screen.rcMonitor) || !usable(frame_)) return fail();
    }
    auto x=[&](LONG v){return MulDiv(v-frame.left,size.cx,width(frame));};
    auto y=[&](LONG v){return MulDiv(v-frame.top,size.cy,height(frame));};
    crop_={x(frame_.left),y(frame_.top),x(frame_.right),y(frame_.bottom)};
    if (!bounded(crop_) || height(crop_)<12) return fail();
    const int goal=std::clamp<int>(height(frame_)/12,20,maxStrips);
    while (registered_<goal && registered_<height(crop_)) {
        if (registered_>=16 && Clock::now()-began>=std::chrono::milliseconds(4)) break;
        auto& next=thumbs_[registered_];
        if (FAILED(DwmRegisterThumbnail(host_,source,&next)) || !next) break;
        ++registered_;
    }
    limit_=registered_;
    if (limit_<12 || !Valid() || !Draw(0.) || !Valid() ||
        !SetWindowPos(host_,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|
                      SWP_NOOWNERZORDER|SWP_SHOWWINDOW) || !IsWindowVisible(host_)) return fail();
    start_=Clock::now();
    return true;
}

bool Genie::Draw(double t) {
    const auto began=Clock::now();
    // 首帧仍是完整矩形，只提交一张。弯曲开始后再启用其余条带。
    auto frame=Sample(frame_,Landing(t),crop_,t,t>0.?limit_:1);
    if (!frame.count || !frame.opacity) return false;
    for (int i=0;i<frame.points;++i) {
        frame.outline[i].x-=bounds_.left;
        frame.outline[i].y-=bounds_.top;
    }
    auto clip=CreatePolygonRgn(frame.outline.data(),frame.points,WINDING);
    if (!clip) return false;
    if (!SetWindowRgn(host_,clip,FALSE)) {DeleteObject(clip);return false;}
    for (int i=0;i<std::max(frame.count,shown_);++i) {
        DWM_THUMBNAIL_PROPERTIES props{};
        props.dwFlags=DWM_TNP_VISIBLE;
        if (i<frame.count) {
            const auto& strip=frame.strips[i];
            props.dwFlags|=DWM_TNP_RECTSOURCE|DWM_TNP_RECTDESTINATION|DWM_TNP_OPACITY;
            props.fVisible=TRUE;
            props.opacity=strip.opacity;
            props.rcSource=strip.source;
            props.rcDestination=strip.destination;
            OffsetRect(&props.rcDestination,-bounds_.left,-bounds_.top);
        }
        if (FAILED(DwmUpdateThumbnailProperties(thumbs_[i],&props))) return false;
    }
    shown_=frame.count;
    phase_=t;
    // 不追补已错过的帧。旧机器或繁忙的合成器可在本段动画内逐级减少条带。
    if (limit_>16 && Clock::now()-began>std::chrono::milliseconds(6))
        limit_=std::max(16,limit_*3/4);
    return true;
}

bool Genie::Tick(Clock::time_point now) {
    if (!Active()) return false;
    const double t=std::chrono::duration<double,std::milli>(now-start_).count()/duration;
    if (t>=1. || !Valid() || (t>phase_ && !Draw(t))) {
        Stop();
        return false;
    }
    return true;
}

} // namespace lume
