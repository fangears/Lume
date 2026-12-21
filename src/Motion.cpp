#include "Motion.h"
#include "Services/GlassSource.h"
#include <cmath>

namespace lume {
namespace {

LONG width(RECT r) { return r.right-r.left; }
LONG height(RECT r) { return r.bottom-r.top; }
POINT center(RECT r) { return {r.left+width(r)/2,r.top+height(r)/2}; }

RECT fit(RECT area,SIZE source) {
    const LONG w=std::clamp<LONG>(MulDiv(height(area),source.cx,source.cy),1,width(area));
    const LONG h=std::clamp<LONG>(MulDiv(width(area),source.cy,source.cx),1,height(area));
    const LONG x=area.left+(width(area)-w)/2,y=area.top+(height(area)-h)/2;
    return {x,y,x+w,y+h};
}

double smooth(double a,double b,double value) {
    double u=std::clamp((value-a)/(b-a),0.,1.);
    return u*u*(3.-2.*u);
}

struct Source {
    HWND window{};
    DWORD pid{},thread{};
    HMONITOR monitor{};
    RECT screen{},frame{},card{};
    Transition::Pose previous{};
    std::array<double,4> velocity{};
    bool iconic{},fromPlacement{};
};

Source inspect(HWND window,RECT card,RECT previousFrame={}) {
    Source s{};
    if (!window || !IsWindowVisible(window) || GetAncestor(window,GA_ROOT)!=window) return {};
    s.thread=GetWindowThreadProcessId(window,&s.pid);
    s.monitor=MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{sizeof(info)};
    if (!s.thread || !GetMonitorInfoW(s.monitor,&info)) return {};
    s.screen=info.rcMonitor;
    RECT frame{};
    s.iconic=IsIconic(window)!=FALSE;
    if (s.iconic) {
        // 已最小化的窗口可能只报告任务栏图标尺寸。优先使用同屏的最后一次真实边界。
        if (!IntersectRect(&frame,&previousFrame,&s.screen) || width(frame)<64 || height(frame)<48 ||
            MonitorFromRect(&previousFrame,MONITOR_DEFAULTTONULL)!=s.monitor) {
            WINDOWPLACEMENT placement{sizeof(placement)};
            if (!GetWindowPlacement(window,&placement)) return {};
            if (placement.flags&WPF_RESTORETOMAXIMIZED) frame=info.rcWork;
            else {
                s.fromPlacement=true;
                frame=placement.rcNormalPosition;
                // 普通窗口返回工作区坐标，工具窗口已是屏幕坐标。
                if (!(GetWindowLongPtrW(window,GWL_EXSTYLE)&WS_EX_TOOLWINDOW))
                    OffsetRect(&frame,info.rcWork.left-s.screen.left,info.rcWork.top-s.screen.top);
            }
        }
    } else if (FAILED(DwmGetWindowAttribute(window,DWMWA_EXTENDED_FRAME_BOUNDS,&frame,sizeof(frame))) &&
               !GetWindowRect(window,&frame)) return {};
    if (!IntersectRect(&s.frame,&frame,&s.screen) || width(s.frame)<64 || height(s.frame)<48) return {};
    // 卡片在另一块显示器时只在窗口所在屏幕底部做一次短距离收放。
    if (!IntersectRect(&s.card,&card,&s.screen) || width(s.card)<4 || height(s.card)<4) {
        const LONG x=center(s.frame).x,y=s.frame.bottom;
        const LONG half=std::min(96L,width(s.frame)/5),h=std::min(112L,height(s.frame)/4);
        s.card={x-half,y-h,x+half,y};
    }
    s.window=window;
    return s;
}

RECT visibleFrame(const Source& s,HTHUMBNAIL thumb) {
    RECT frame=s.frame;
    // 还原位置包含两侧及底部的隐形调整边框。只在三边尺寸吻合时消除这段偏移。
    SIZE size{};
    if (s.fromPlacement && SUCCEEDED(DwmQueryThumbnailSourceSize(thumb,&size))) {
        const LONG inset=height(frame)-size.cy;
        if (inset>0 && inset<=32 && width(frame)-size.cx==2*inset && size.cx>=64 && size.cy>=48) {
            frame.left+=inset;
            frame.right-=inset;
            frame.bottom-=inset;
        }
    }
    return frame;
}

LRESULT CALLBACK overlay(HWND hwnd,UINT msg,WPARAM w,LPARAM l) {
    if (msg==WM_NCHITTEST) return HTTRANSPARENT;
    if (msg==WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (msg==WM_ERASEBKGND) return 1;
    return DefWindowProcW(hwnd,msg,w,l);
}

} // namespace

void Transition::Layer::Clear() {
    if (thumb) DwmUnregisterThumbnail(thumb);
    *this={};
}

Transition::Pose Transition::Path::Sample(double t,bool entering,bool paired) const {
    // 两张窗口只错开约一帧。被打断的轨迹立即响应，不再等下一段入场。
    const double start=paired && entering && !resumed ? .045 : 0.;
    const double end=paired && !entering ? .91 : 1.;
    const double u=std::clamp((t-start)/(end-start),0.,1.);
    const double r=1.-u,r2=r*r,r3=r2*r;
    // 轻起步，落点速度和加速度为零。反向时只由上一帧速度决定起步方向，
    // 动量在前段消散，不把旧速度带到新的落点。
    const double q=1.-r3*(1.+(resumed?3.:entering?2.65:2.38)*u);
    const double lift=q*(1.-q);
    const double scale=q+(entering?-.14:.17)*lift;
    const double carry=u*r3*r3*r*(end-start);
    const auto edge=[&](LONG a,LONG b,LONG bend,LONG delta,int i) {
        return std::lround(std::lerp(double(a),double(b),q)+.5*(q-scale)*delta+
                           4.*bend*lift+tangent[i]*carry);
    };
    const LONG dw=width(to)-width(from),dh=height(to)-height(from);
    const LONG x=edge(from.left,to.left,arc.x,dw,0),y=edge(from.top,to.top,arc.y,dh,1);
    const LONG right=std::max(x+1,edge(from.right,to.right,arc.x,-dw,2));
    const LONG bottom=std::max(y+1,edge(from.bottom,to.bottom,arc.y,-dh,3));
    // 入场末帧整体交给真实窗口。近乎不可见的入场立刻反向时不把它闪回全亮。
    const double solid=entering ? std::lerp(double(initial),255.,smooth(0.,.14,u)) : initial;
    const double opacity=entering?(u<1.?solid:0.):solid*(1.-smooth(.81,1.,u));
    return {{x,y,right,bottom},static_cast<BYTE>(std::lround(opacity))};
}

void Transition::Layer::Verify() {
    if (!thumb) return;
    DWORD owner{};
    if (GetWindowThreadProcessId(source,&owner)!=thread || owner!=pid || !IsWindowVisible(source)) Clear();
}

Transition::Pose Transition::Layer::At(double t) const {
    auto pose=Sample(t,entering,paired);
    if (correctedAt>0. && t<1.) {
        const double end=!entering && paired ? .91 : 1.;
        const double weight=1.-smooth(correctedAt,std::min(end,correctedAt+.34),t);
        auto& r=pose.area;
        r.left+=std::lround(correction.left*weight);
        r.top+=std::lround(correction.top*weight);
        r.right=std::max(r.left+1,r.right+std::lround(correction.right*weight));
        r.bottom=std::max(r.top+1,r.bottom+std::lround(correction.bottom*weight));
    }
    return pose;
}

void Transition::Layer::Redirect(RECT destination,double t) {
    if (!thumb || EqualRect(&destination,&to) || t>=(!entering && paired?.91:1.)) return;
    // 实窗还原或连续调度导致卡片换行时，从当前像素位置平滑吸收修正。
    const bool moving=t>0. && shown.opacity;
    const auto before=moving?At(t).area:RECT{};
    to=destination;
    correctedAt=0.;
    if (moving) {
        const auto after=At(t).area;
        correction={before.left-after.left,before.top-after.top,before.right-after.right,before.bottom-after.bottom};
        correctedAt=t;
    }
}

std::array<double,4> Transition::Layer::Velocity() const {
    if (!shown.opacity || !duration) return {};
    // 取最后一次已提交的时间点，不以鼠标消息到达时间推测位置。
    const double dt=std::min(phase,4./duration);
    const double a=phase-dt,b=std::min(1.,phase+std::max(dt,.5/duration));
    if (b<=a) return {};
    const auto x=At(a).area,y=At(b).area;
    const double step=1./((b-a)*duration);
    return {(y.left-x.left)*step,(y.top-x.top)*step,(y.right-x.right)*step,(y.bottom-x.bottom)*step};
}

Transition::Blend Transition::Compositing() const {
    Blend mix{};
    size_t count=0;
    auto add=[&](const Layer& layer) {
        if (layer.source) mix.layers[count++]={layer.source,layer.shown.opacity};
    };
    add(out_);add(in_);
    for (const auto& trail:tails_) add(trail);
    return mix;
}

Transition::Pose Transition::Visible(HWND source) const {
    if (!source) return {};
    if (out_.source==source) return out_.shown;
    if (in_.source==source) return in_.shown;
    for (const auto& layer:tails_) if (layer.source==source) return layer.shown;
    return {};
}

bool Transition::SetLanding(HWND source,RECT destination) {
    if (!source || IsRectEmpty(&destination)) return false;
    auto move=[&](Layer& layer) {
        if (layer.source!=source) return false;
        // 程序坞收起沿用底部图标位置，只跟随预览列内的行变化。
        if (std::abs(center(layer.to).x-center(destination).x)>std::max(width(destination),width(layer.to))) return false;
        layer.Redirect(fit(destination,{width(layer.from),height(layer.from)}),layer.phase);
        return true;
    };
    if (move(out_)) return true;
    for (auto& layer:tails_) if (move(layer)) return true;
    return false;
}

void Transition::Layer::Draw(Pose next,const RECT& host) {
    if (!thumb) return;
    // 圆弧靠近屏幕边缘时只限制位移，不挤压图像。
    const LONG x=std::clamp(next.area.left,host.left,std::max(host.left,host.right-width(next.area)));
    const LONG y=std::clamp(next.area.top,host.top,std::max(host.top,host.bottom-height(next.area)));
    OffsetRect(&next.area,x-next.area.left,y-next.area.top);
    // 同一像素位置和透明度只提交一次，尚未入场的缩略图也不需要更新。
    if (next.opacity==shown.opacity && (!next.opacity || EqualRect(&next.area,&shown.area))) return;
    RECT dest=next.area;
    RECT visible=dest;
    bool clipped=false;
    if (next.opacity && !IsRectEmpty(&clip)) {
        if (!IntersectRect(&visible,&dest,&clip)) visible={};
        else clipped=!EqualRect(&visible,&dest);
    }
    DWM_THUMBNAIL_PROPERTIES props{};
    props.dwFlags=DWM_TNP_RECTDESTINATION|DWM_TNP_VISIBLE|DWM_TNP_OPACITY;
    if (next.opacity && IsRectEmpty(&visible)) {
        props.fVisible=FALSE;
        props.opacity=0;
        props.rcDestination={0,0,1,1};
    } else {
        props.rcDestination=visible;
        OffsetRect(&props.rcDestination,-host.left,-host.top);
        props.fVisible=next.opacity!=0;
        props.opacity=next.opacity;
        if (clipped) {
            SIZE srcSize{};
            const LONG dw=width(dest),dh=height(dest);
            if (dw>0 && dh>0 && SUCCEEDED(DwmQueryThumbnailSourceSize(thumb,&srcSize)) &&
                srcSize.cx>0 && srcSize.cy>0) {
                RECT src{
                    MulDiv(visible.left-dest.left,srcSize.cx,dw),
                    MulDiv(visible.top-dest.top,srcSize.cy,dh),
                    MulDiv(visible.right-dest.left,srcSize.cx,dw),
                    MulDiv(visible.bottom-dest.top,srcSize.cy,dh)
                };
                src.left=std::clamp(src.left,0L,std::max(0L,srcSize.cx-1));
                src.top=std::clamp(src.top,0L,std::max(0L,srcSize.cy-1));
                src.right=std::clamp(src.right,src.left+1,srcSize.cx);
                src.bottom=std::clamp(src.bottom,src.top+1,srcSize.cy);
                props.dwFlags|=DWM_TNP_RECTSOURCE;
                props.rcSource=src;
            }
        }
    }
    if (FAILED(DwmUpdateThumbnailProperties(thumb,&props))) Clear();
    else {
        shown=next;
        drawn=props.fVisible?visible:RECT{};
    }
}

bool Transition::Start(HWND source,RECT origin,bool minimizing) {
    return minimizing ? Start(source,origin,nullptr,{}) : Start(nullptr,{},source,origin);
}

// 过渡底图和两路缩略图在同一宿主内。到达前不透出真实窗口的系统动画。
BYTE Transition::BackgroundOpacity(double t,bool) {
    return t<1.?255:0;
}

void Transition::Uncover() {
    if (curtain_) DwmUnregisterThumbnail(curtain_);
    curtain_=nullptr;
    if (wallpaper_) DestroyWindow(wallpaper_);
    wallpaper_=nullptr;
    mapSize_={};
    covered_={};
    coveredSource_={};
}

RECT Transition::SourceRect(RECT screen,SIZE mapSize,RECT area) {
    const LONG sw=width(screen),sh=height(screen);
    if (sw<=0 || sh<=0 || mapSize.cx<=0 || mapSize.cy<=0) return {};
    RECT clamped{};
    if (!IntersectRect(&clamped,&area,&screen)) return {};
    // 1:1 原生分辨率转场底图：严格整数平移，零缩放、零取整漂移。
    if (mapSize.cx==sw && mapSize.cy==sh) {
        return {clamped.left-screen.left,clamped.top-screen.top,
                clamped.right-screen.left,clamped.bottom-screen.top};
    }
    auto mapAxis=[](LONG delta,LONG span,LONG target) -> LONG {
        return static_cast<LONG>(std::lround(static_cast<double>(delta)*target/span));
    };
    RECT src{
        std::clamp(mapAxis(clamped.left-screen.left,sw,mapSize.cx),0L,std::max(0L,mapSize.cx-1)),
        std::clamp(mapAxis(clamped.top-screen.top,sh,mapSize.cy),0L,std::max(0L,mapSize.cy-1)),
        std::clamp(mapAxis(clamped.right-screen.left,sw,mapSize.cx),1L,mapSize.cx),
        std::clamp(mapAxis(clamped.bottom-screen.top,sh,mapSize.cy),1L,mapSize.cy)
    };
    if (src.right<=src.left) src.right=std::min(mapSize.cx,src.left+1);
    if (src.bottom<=src.top) src.bottom=std::min(mapSize.cy,src.top+1);
    return src;
}

void Transition::Cover(const GlassBand& band,RECT area) {
    if (band.columns<1 || band.rows<1 || band.columns>8192 || band.rows>8192 ||
        static_cast<std::uint64_t>(band.columns)*band.rows>36000000ull ||
        band.pixels.size()!=size_t(band.columns)*band.rows || IsRectEmpty(&band.monitor)) return;
    if (IsRectEmpty(&area) || !EqualRect(&band.monitor,&screen_)) return;
    const int w=band.columns,h=band.rows;
    const int vx=GetSystemMetrics(SM_XVIRTUALSCREEN),vy=GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int vw=GetSystemMetrics(SM_CXVIRTUALSCREEN),vh=GetSystemMetrics(SM_CYVIRTUALSCREEN);
    // 离屏壁纸宿主放在虚拟桌面之外，避免负坐标越界；超宽场景回退到虚拟桌面下方。
    int offX=vx-w-32,offY=vy;
    if (offX<-30000) {
        offX=vx;
        offY=vy+vh+32;
    }
    wallpaper_=CreateWindowExW(WS_EX_NOACTIVATE|WS_EX_TRANSPARENT|WS_EX_TOOLWINDOW|WS_EX_LAYERED,
        L"Lume.Transition",L"",WS_POPUP|WS_DISABLED,offX,offY,w,h,
        nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    RECT actual{},desktop{vx,vy,vx+vw,vy+vh};
    RECT overlap{};
    if (!wallpaper_ || !GetWindowRect(wallpaper_,&actual) || IntersectRect(&overlap,&desktop,&actual) ||
        width(actual)!=w || height(actual)!=h) {Uncover();return;}
    BITMAPINFO format{};
    format.bmiHeader={sizeof(BITMAPINFOHEADER),w,-h,1,32,BI_RGB};
    const auto dc=CreateCompatibleDC(nullptr);
    void* pixels{};
    auto map=CreateDIBSection(nullptr,&format,DIB_RGB_COLORS,&pixels,nullptr,0);
    BOOL ready=FALSE;
    if (dc && map && pixels) {
        auto before=SelectObject(dc,map);
        std::copy(band.pixels.begin(),band.pixels.end(),static_cast<DWORD*>(pixels));
        POINT from{},to{actual.left,actual.top};
        SIZE dimensions{w,h};
        BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
        ready=UpdateLayeredWindow(wallpaper_,nullptr,&to,&dimensions,dc,&from,0,&blend,ULW_ALPHA);
        SelectObject(dc,before);
    }
    if (map) DeleteObject(map);
    if (dc) DeleteDC(dc);
    if (ready) SetWindowPos(wallpaper_,HWND_BOTTOM,0,0,0,0,SWP_NOACTIVATE|SWP_NOMOVE|SWP_NOSIZE|SWP_SHOWWINDOW);
    SIZE size{};
    if (!ready || FAILED(DwmRegisterThumbnail(host_,wallpaper_,&curtain_)) ||
        FAILED(DwmQueryThumbnailSourceSize(curtain_,&size)) || size.cx!=w || size.cy!=h) {Uncover();return;}
    mapSize_=size;
    if (!Enclose(area)) Uncover();
}

bool Transition::Enclose(RECT area) {
    if (!curtain_ || IsRectEmpty(&area)) return false;
    // 同一张底图覆盖新旧范围，包括系统还原时发生的尺寸变化。只扩展，不在中途挖洞。
    RECT needed{},padded{};
    if (!IntersectRect(&needed,&area,&screen_)) return false;
    padded=needed;
    const auto pad=std::clamp(std::min(width(screen_),height(screen_))/56,10L,36L);
    InflateRect(&padded,pad,pad);
    MONITORINFO info{sizeof(info)};
    RECT clip=screen_;
    if (GetMonitorInfoW(MonitorFromRect(&screen_,MONITOR_DEFAULTTONULL),&info)) {
        // 无边框全屏仍可能铺到屏幕顶端。各边独立裁掉阴影余量，不能盖住左侧预览。
        if (needed.left>=info.rcWork.left) clip.left=info.rcWork.left;
        if (needed.right<=info.rcWork.right) clip.right=info.rcWork.right;
        if (needed.top>=info.rcWork.top) clip.top=info.rcWork.top;
        if (needed.bottom<=info.rcWork.bottom && !coverBottom_) clip.bottom=info.rcWork.bottom;
        // 隐藏系统任务栏时，延伸底部同源壁纸遮罩至屏幕底边（宿主锚定在程序坞下方），
        // 挡住系统原生最小化动画飞向任务栏区域时在程序坞两侧/背后划过的边缘。
        if (coverBottom_ && info.rcWork.bottom<screen_.bottom) padded.bottom=screen_.bottom;
    }
    if (!IntersectRect(&padded,&padded,&clip)) return false;
    RECT combined{};
    UnionRect(&combined,&covered_,&padded);
    if (EqualRect(&combined,&covered_)) return true;
    DWM_THUMBNAIL_PROPERTIES p{};
    p.dwFlags=DWM_TNP_VISIBLE|DWM_TNP_OPACITY|DWM_TNP_RECTSOURCE|DWM_TNP_RECTDESTINATION;
    p.rcSource=SourceRect(screen_,mapSize_,combined);
    p.rcDestination=combined;
    OffsetRect(&p.rcDestination,-bounds_.left,-bounds_.top);
    p.fVisible=TRUE;
    p.opacity=255;
    if (IsRectEmpty(&p.rcSource) || FAILED(DwmUpdateThumbnailProperties(curtain_,&p))) return false;
    covered_=combined;
    coveredSource_=p.rcSource;
    return true;
}

void Transition::AnchorHost() {
    if (!host_) return;
    HWND after=HWND_TOPMOST;
    if (shellFloor_ && IsWindow(shellFloor_) && IsWindowVisible(shellFloor_) &&
        (GetWindowLongPtrW(shellFloor_,GWL_EXSTYLE)&WS_EX_TOPMOST)) {
        after=shellFloor_;
    }
    SetWindowPos(host_,after,0,0,0,0,SWP_NOACTIVATE|SWP_NOSIZE|SWP_NOMOVE|SWP_NOOWNERZORDER);
}

void Transition::AlignArrival(double t) {
    if (!trackArrival_ || !in_.thumb || IsIconic(in_.source)) return;
    if (awaitingRestore_) {
        // 还原动作可能把真实窗口重新提到合成宿主上面。只调整自己的无焦点宿主一次。
        awaitingRestore_=false;
        AnchorHost();
    }
    RECT frame{},actual{};
    if (FAILED(DwmGetWindowAttribute(in_.source,DWMWA_EXTENDED_FRAME_BOUNDS,&frame,sizeof(frame))) &&
        !GetWindowRect(in_.source,&frame)) return;
    if (!IntersectRect(&actual,&screen_,&frame) || width(actual)<64 || height(actual)<48 ||
        EqualRect(&actual,&in_.to)) return;
    // 最小化窗口报告的还原矩形只是估计。应用实际展开后以最终边界为准。
    if (!IsRectEmpty(&in_.clip)) {
        if (actual.top<work_.top) in_.clip.top=screen_.top;
        if (actual.bottom>work_.bottom) in_.clip.bottom=screen_.bottom;
    }
    if (curtain_ && !Enclose(actual)) {Stop();return;}
    in_.Redirect(actual,t);
}

bool Transition::Start(HWND outgoing,RECT outgoingCard,HWND incoming,RECT incomingCard,RECT outgoingFrame,
                       const GlassBand* background,HWND shellFloor,bool coverBottom) {
    if (outgoing==incoming) { Stop(); return false; }
    auto leaving=inspect(outgoing,outgoingCard,outgoingFrame);
    auto entering=inspect(incoming,incomingCard);
    if (entering.window && leaving.monitor!=entering.monitor) leaving={};
    // 窗口事件合并时列表可能还停留在上一次点击。以本屏正在展开的画面为退场来源。
    if (in_.thumb && in_.source!=incoming && in_.source!=outgoing && entering.window &&
        EqualRect(&entering.screen,&screen_) && in_.shown.opacity) {
        auto current=inspect(in_.source,in_.from,in_.to);
        if (current.window && current.pid==in_.pid && current.thread==in_.thread &&
            current.monitor==entering.monitor) leaving=current;
    }
    // 极快反向时，新窗口尚未出现，不能突然把它以完整尺寸放回前景。
    if (leaving.window && leaving.window==in_.source && leaving.pid==in_.pid &&
        leaving.thread==in_.thread && IsRectEmpty(&in_.shown.area)) leaving={};
    const RECT screen=entering.window?entering.screen:leaving.screen;
    // 快速反向点击时沿用该源实际显示的最后一帧，不再从最大尺寸或卡片起跳。
    RECT bounds{};
    auto each=[&](auto f) {
        f(out_);
        f(in_);
        for (auto& tail:tails_) f(tail);
    };
    each([](Layer& l){l.Verify();});
    for (auto* s:{&leaving,&entering}) {
        if (!s->window) continue;
        UnionRect(&bounds,&bounds,&s->frame);
        UnionRect(&bounds,&bounds,&s->card);
        each([&](const Layer& layer) {
            if (layer.source==s->window && layer.pid==s->pid && layer.thread==s->thread &&
                layer.shown.opacity && MonitorFromRect(&layer.shown.area,MONITOR_DEFAULTTONULL)==s->monitor) {
                s->previous=layer.shown;
                s->velocity=layer.Velocity();
                UnionRect(&bounds,&bounds,&s->previous.area);
            }
        });
    }
    if (IsRectEmpty(&bounds)) { Stop(); return false; }
    const LONG bend=std::min(width(screen),height(screen))/36;
    InflateRect(&bounds,bend,bend);
    RECT next{};
    if (!IntersectRect(&next,&bounds,&screen)) { Stop(); return false; }
    const bool useCover=background && EqualRect(&background->monitor,&screen);
    // 宿主没有重定向位图，实际提交的内容仍然只有运动区域。给还原后的位置修正留出空间。
    if (useCover) next=screen;
    // 现有宿主仍能覆盖轨迹时，直接替换两路缩略图，避免反向切换时闪烁。
    RECT shared{};
    const bool reuse=host_ && EqualRect(&screen_,&screen) && IntersectRect(&shared,&bounds_,&next) &&
                     EqualRect(&shared,&next) && useCover==Backed();
    if (!reuse) { Stop(); bounds_=next; }
    constexpr auto name=L"Lume.Transition";
    const HINSTANCE instance=GetModuleHandleW(nullptr);
    static const bool registered=[&] {
        WNDCLASSW wc{};
        wc.hInstance=instance;
        wc.lpszClassName=name;
        wc.lpfnWndProc=overlay;
        return RegisterClassW(&wc) || GetLastError()==ERROR_CLASS_ALREADY_EXISTS;
    }();
    if (!registered) return false;
    // 两路实时缩略图共享透明宿主。不分配屏幕位图，也不触碰外部窗口的属性。
    if (!reuse)
        host_=CreateWindowExW(WS_EX_NOACTIVATE|WS_EX_TOPMOST|WS_EX_TRANSPARENT|WS_EX_TOOLWINDOW|
            WS_EX_NOREDIRECTIONBITMAP,name,L"",WS_POPUP|WS_DISABLED,
            bounds_.left,bounds_.top,width(bounds_),height(bounds_),nullptr,nullptr,instance,nullptr);
    if (!host_) return false;
    screen_=screen;
    MONITORINFO monInfo{sizeof(monInfo)};
    work_=GetMonitorInfoW(MonitorFromRect(&screen_,MONITOR_DEFAULTTONULL),&monInfo)?monInfo.rcWork:screen_;
    shellFloor_=shellFloor;
    coverBottom_=coverBottom && shellFloor_!=nullptr;
    AnchorHost();
    trackArrival_=useCover && entering.window;
    awaitingRestore_=trackArrival_ && entering.iconic;
    if (useCover) {
        RECT footprint{};
        UnionRect(&footprint,&entering.frame,&leaving.frame);
        if (curtain_) {
            if (!Enclose(footprint)) {Stop();return false;}
        } else Cover(*background,footprint);
        if (!curtain_) {Stop();return false;}
    }
    // 每个源在同一时刻只有一个可见副本。退场沿用原缩略图，入场最后注册，始终位于上层。
    Layer retreat{},arrival{};
    auto attach=[&](Layer& layer,const Source& s,bool arriving) {
        if (!s.window) return;
        if (!arriving) each([&](Layer& old) {
            if (!old.thumb || old.source!=s.window || old.thread!=s.thread || old.pid!=s.pid) return;
            layer.thumb=old.thumb;
            layer.shown=old.shown;
            old={};
        });
        if (!layer.thumb && FAILED(DwmRegisterThumbnail(host_,s.window,&layer.thumb))) return;
        const RECT frame=visibleFrame(s,layer.thumb);
        SIZE size{width(frame),height(frame)};
        if ((!s.iconic && FAILED(DwmQueryThumbnailSourceSize(layer.thumb,&size))) || size.cx<=0 || size.cy<=0) {
            layer.Clear();
            return;
        }
        layer.entering=arriving;
        layer.source=s.window;
        layer.thread=s.thread;
        layer.pid=s.pid;
        layer.from=fit(arriving?s.card:frame,size);
        layer.to=fit(arriving?frame:s.card,size);
        if (s.previous.opacity) {
            layer.from=s.previous.area;
            layer.resumed=true;
        }
        const POINT a=center(layer.from),b=center(layer.to);
        const LONG dx=std::abs(b.x-a.x),dy=std::abs(b.y-a.y);
        const LONG depth=std::min(bend,std::max(dx,dy)/30);
        // 单向收放共用同一条弧线，双向时沿两张卡片的顺序向两侧分开。
        if (!leaving.window || !entering.window) {
            if (dx>=dy) layer.arc.y=-depth;
            else layer.arc.x=center(s.card).x<center(s.screen).x?depth:-depth;
        } else {
            const POINT first=center(leaving.card),second=center(entering.card);
            if (dx>=dy) layer.arc.y=(arriving==(second.y<=first.y))?-depth:depth;
            else layer.arc.x=(arriving==(second.x<=first.x))?-depth:depth;
        }
        // 非全屏窗口限制在工作区上下边界内，收敛探向任务栏/程序坞或顶栏的弧度，并同步配置渲染裁剪框。
        const LONG clipTop=std::min(layer.from.top,layer.to.top)>=work_.top?work_.top:screen_.top;
        const LONG clipBottom=std::max(layer.from.bottom,layer.to.bottom)<=work_.bottom?work_.bottom:screen_.bottom;
        layer.clip={screen_.left,clipTop,screen_.right,clipBottom};
        if (layer.arc.y>0 && clipBottom==work_.bottom) {
            const LONG slack=std::max(0L,work_.bottom-std::max(layer.from.bottom,layer.to.bottom));
            layer.arc.y=std::min(layer.arc.y,slack);
        } else if (layer.arc.y<0 && clipTop==work_.top) {
            const LONG slack=std::max(0L,std::min(layer.from.top,layer.to.top)-work_.top);
            layer.arc.y=std::max(layer.arc.y,-slack);
        }
    };
    attach(retreat,leaving,false);
    attach(arrival,entering,true);
    if ((!retreat.thumb && !arrival.thumb) || (curtain_ && entering.window && !arrival.thumb)) {
        retreat.Clear();arrival.Clear();Stop();return false;
    }
    paired_=retreat.thumb && arrival.thumb;
    int length=paired_?pairedMs:retreat.thumb?collapseMs:expandMs;
    if (reuse) {
        // 反向只走剩下的行程。新点击永不排队，完整的新入场也不会被压缩成一闪。
        double distance=0.;
        auto travel=[&](const Layer& l,const Source& src) {
            if (!l.thumb) return;
            const auto span=[](RECT a,RECT b) {
                return std::max({std::abs(a.left-b.left),std::abs(a.top-b.top),
                                 std::abs(a.right-b.right),std::abs(a.bottom-b.bottom),1L});
            };
            distance=std::max(distance,l.resumed?std::min(1.,double(span(l.from,l.to))/span(src.card,src.frame)):1.);
        };
        travel(retreat,leaving);travel(arrival,entering);
        length=static_cast<int>(std::lround(std::lerp(116.,paired_?254.:225.,std::sqrt(distance))));
    }
    auto prepare=[&](Layer& l,const Source& src,BYTE alpha) {
        if (!l.thumb) return;
        l.paired=paired_;
        l.duration=length;
        l.initial=l.resumed?src.previous.opacity:alpha;
        if (l.resumed) {
            // 限制意外尺寸变化带来的极端速度，正常像素速度不受影响。
            const double limit=std::max(width(screen),height(screen))*2.8;
            for (size_t i=0;i<l.tangent.size();++i)
                l.tangent[i]=std::clamp(src.velocity[i]*length,-limit,limit);
        }
        l.Draw(l.At(0.),bounds_);
    };
    prepare(retreat,leaving,255);
    prepare(arrival,entering,paired_?0:210);
    if (entering.window && !arrival.thumb && curtain_) {
        retreat.Clear();Stop();return false;
    }
    // 新的入场已提交后才撤销旧注册。被第三个应用打断时，较早的退场继续走完原轨迹。
    std::array<Layer,tailCapacity> pending{};
    size_t count=0;
    auto carry=[&](Layer& layer) {
        if (layer.thumb && layer.shown.opacity && !layer.entering &&
            layer.source!=retreat.source && layer.source!=arrival.source && count<pending.size()) {
            layer.offset=layer.phase;
            pending[count++]=layer;
            layer={};
        } else layer.Clear();
    };
    carry(out_);carry(in_);
    for (auto& tail:tails_) carry(tail);
    tails_=pending;
    in_=arrival;out_=retreat;
    motion_.Begin(0,1,length);
    if (!Tick(motion_.began)) return false;
    if (!reuse) {
        AnchorHost();
        ShowWindow(host_,SW_SHOWNOACTIVATE);
    }
    return true;
}

bool Transition::Tick(Clock::time_point now) {
    if (!host_) return false;
    const double t=motion_.Progress(now);
    if (t>=1.) { Stop(); return false; }
    out_.Verify();
    in_.Verify();
    if (trackArrival_ && !in_.thumb) {Stop();return false;}
    AlignArrival(t);
    if (!host_) return false;
    auto advance=[&](Layer& leg,double u) {
        if (!leg.thumb) return;
        leg.phase=u;
        const auto next=leg.At(u);
        leg.Draw(next,bounds_);
        if (!leg.entering && leg.thumb && !next.opacity && u>.6) leg.Clear();
    };
    bool retiring=false;
    for (auto& leg:tails_) if (leg.thumb) {
        leg.Verify();
        if (!leg.thumb) continue;
        const double remaining=1.-leg.offset;
        advance(leg,std::min(1.,leg.offset+t*std::max(remaining,double(motion_.duration)/leg.duration)));
        retiring|=leg.thumb!=nullptr;
    }
    advance(out_,t);
    advance(in_,t);
    if ((!retiring && !out_.thumb && !in_.thumb) || (trackArrival_ && !in_.thumb)) Stop();
    return Active();
}

void Transition::Stop() {
    // 先整体撤下宿主，避免注销其中一条缩略图期间露出单独的背景帧。
    if (host_) ShowWindow(host_,SW_HIDE);
    trackArrival_=awaitingRestore_=coverBottom_=false;
    shellFloor_=nullptr;
    screen_=work_={};
    for (auto& tail:tails_) tail.Clear();
    out_.Clear();
    in_.Clear();
    Uncover();
    if (host_) DestroyWindow(host_);
    host_=nullptr;
}
} // namespace lume
