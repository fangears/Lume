// 可选的独立实窗测试。全部内容、指针坐标及转场来源均由本进程构造，不驱动真实鼠标。
#include "src/DockMotion.h"
#include "src/StageView.h"
#include "src/FrameClock.h"
#include "SampleScene.h"
#include <shellapi.h>
#include <shlobj.h>
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <vector>

namespace {
using namespace lume;
constexpr int w=880,h=518;
struct Sample {
    HWND pad{},host{},dock{};
    HWND windows[3]{};
    HDC cached[3]{};
    HBITMAP pictures[3]{};
    HGDIOBJ previous[3]{};
    HICON icons[3]{};
    HDC dc{};
    HBITMAP bitmap{};
    HGDIOBJ old{};
    Model m;
    DockGlass glass;
    DockPalette palette;
    GlassBand stage;
    StageView rail;
    Transition transition;
    POINT base{480,205};
    HINSTANCE module{GetModuleHandleW(nullptr)};
    static LRESULT CALLBACK Proc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
        if (msg==WM_NCCREATE) SetWindowLongPtrW(hwnd,GWLP_USERDATA,
            reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
        if (msg==WM_PAINT) {
            auto p=reinterpret_cast<Sample*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
            PAINTSTRUCT ps{};
            auto target=BeginPaint(hwnd,&ps);
            if (p && hwnd==p->pad) BitBlt(target,0,0,w,h,p->dc,0,0,SRCCOPY);
            if (p) for (int i=0;i<3;++i) if (hwnd==p->windows[i]) {
                RECT rect{};
                GetClientRect(hwnd,&rect);
                if (p->cached[i]) BitBlt(target,0,0,rect.right,rect.bottom,p->cached[i],0,0,SRCCOPY);
                else sample::Miniature(target,rect,i,false);
            }
            EndPaint(hwnd,&ps);
            return 0;
        }
        if (msg==WM_CLOSE) {PostQuitMessage(0);return 0;}
        if (msg==WM_ERASEBKGND) return 1;
        if (msg==WM_MOUSEACTIVATE) return MA_NOACTIVATE;
        return DefWindowProcW(hwnd,msg,wp,lp);
    }
    HWND make(DWORD ex,int x,int y,int width,int height,LPCWSTR name=L"") {
        auto result=CreateWindowExW(ex|WS_EX_TOPMOST|WS_EX_NOACTIVATE,L"Lume.Test.Native",name,WS_POPUP,
            base.x+x,base.y+y,width,height,nullptr,nullptr,module,this);
        return result;
    }
    bool setup(bool visual,int dpi,int rapidScale=0) {
        WNDCLASSW cls{};
        cls.lpszClassName=L"Lume.Test.Native";
        cls.lpfnWndProc=Proc;
        cls.hInstance=module;
        if (!RegisterClassW(&cls)) return false;
        base.x=std::max(0,(GetSystemMetrics(SM_CXSCREEN)-w)/2);
        base.y=std::max(0,(GetSystemMetrics(SM_CYSCREEN)-h)/2);
        m.height=h;
        m.width=w;
        m.dockBottom=h;
        m.stageMode=true;
        auto primary=MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY);
        if (rapidScale==192) {
            HMONITOR side{};
            EnumDisplayMonitors(nullptr,nullptr,[](HMONITOR d,HDC,LPRECT,LPARAM p)->BOOL {
                MONITORINFO info{sizeof(info)};
                if (GetMonitorInfoW(d,&info) && !(info.dwFlags&MONITORINFOF_PRIMARY)) {
                    *reinterpret_cast<HMONITOR*>(p)=d;
                    return FALSE;
                }
                return TRUE;
            },reinterpret_cast<LPARAM>(&side));
            MONITORINFO info{sizeof(info)};
            if (side && GetMonitorInfoW(side,&info)) {
                primary=side;
                const auto r=info.rcMonitor;
                base={(r.left+r.right-w)/2,(r.top+r.bottom-h)/2};
            }
        }
        m.displays={primary};
        if (visual) {
            dc=CreateCompatibleDC(nullptr);
            BITMAPINFO info{};
            info.bmiHeader={sizeof(BITMAPINFOHEADER),w,-h,1,32,BI_RGB};
            void* bits{};
            bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
            if (!bitmap || !bits) return false;
            old=SelectObject(dc,bitmap);
            sample::Background(dc,w,h);
            GdiFlush();
            int step=7,rows=32,columns=(w+step-1)/step;
            std::vector<Pixel> samples;
            for (int y=0;y<rows;++y) for (int x=0;x<columns;++x) {
                auto cy=h-(rows-y)*step+step/2,cx=std::min(w-1,x*step+step/2);
                samples.push_back(static_cast<Pixel*>(bits)[cy*w+cx]|0xff000000);
            }
            palette.bands.push_back(GlassSource::Blur({base.x,base.y,base.x+w,base.y+h},step,rows,columns,std::move(samples)));
            MONITORINFO infoScreen{sizeof(infoScreen)};
            GetMonitorInfoW(primary,&infoScreen);
            const auto screen=infoScreen.rcMonitor;
            // 构造一张与测试背景对齐的小图，绝不读取系统桌面。
            auto sizeX=screen.right-screen.left,sizeY=screen.bottom-screen.top;
            const int gap=std::max(1,int(std::max(sizeX,sizeY)+479)/480);
            stage={screen,gap,(sizeY+gap-1)/gap,(sizeX+gap-1)/gap,{}};
            for (int y=0;y<stage.rows;++y) for(int x=0;x<stage.columns;++x) {
                int cy=std::clamp<int>(screen.top+MulDiv(2*y+1,sizeY,2*stage.rows)-base.y,0,h-1);
                int cx=std::clamp<int>(screen.left+MulDiv(2*x+1,sizeX,2*stage.columns)-base.x,0,w-1);
                stage.pixels.push_back(static_cast<Pixel*>(bits)[cy*w+cx]|0xff000000);
            }
            pad=make(WS_EX_APPWINDOW|WS_EX_LAYERED,0,0,w,h,L"Lume · Native preview");
            SetLayeredWindowAttributes(pad,0,254,LWA_ALPHA);
            ShowWindow(pad,SW_SHOWNOACTIVATE);
            UpdateWindow(pad);
        } else {
            base.x=std::max(0,(GetSystemMetrics(SM_CXSCREEN)-MulDiv(w,dpi,96))/2);
            base.y=GetSystemMetrics(SM_CYSCREEN)-MulDiv(h,dpi,96)-165;
        }
        std::vector<WindowItem> apps;
        for (int i=0;i<3;++i) {
            icons[i]=sample::AppIcon(i);
            if (visual) {
                // 实际应用在自己的线程绘图。压测预先生成内容，避免把示例插画生成计入微光。
                if (rapidScale) {
                    cached[i]=CreateCompatibleDC(dc);
                    pictures[i]=CreateCompatibleBitmap(dc,404,253);
                    if (!cached[i] || !pictures[i]) return false;
                    previous[i]=SelectObject(cached[i],pictures[i]);
                    sample::Miniature(cached[i],{0,0,404,253},i,false);
                }
                windows[i]=rapidScale?make(WS_EX_TOOLWINDOW,399+i*16,64+i*40,404,253):
                                        make(WS_EX_TOOLWINDOW,218+i*145,30+i*82,320,192);
                ShowWindow(windows[i],SW_SHOWNOACTIVATE);
                UpdateWindow(windows[i]);
            }
            const auto name=std::to_wstring(i);
            auto hwnd=visual?windows[i]:reinterpret_cast<HWND>(UINT_PTR(1+i));
            apps.push_back({hwnd,GetCurrentProcessId(),name,name,name,icons[i],false,false,primary});
        }
        m.SetWindows(std::move(apps));
        if (visual) {
            host=make(WS_EX_TOOLWINDOW|WS_EX_NOREDIRECTIONBITMAP,0,0,1,1);
            auto l=m.Rail(true,primary,h-72);
            rail.Sync(host,l,m,96,{},palette);
            rail.Place(host,{base.x+l.bounds.x,base.y+l.bounds.y},0);
        }
        dock=make(WS_EX_TOOLWINDOW|WS_EX_LAYERED|WS_EX_TRANSPARENT,0,0,1,1);
        if (!draw(m.Dock(),dpi)) return false;
        ShowWindow(dock,SW_SHOWNOACTIVATE);
        return true;
    }
    bool draw(const Layout& l,int dpi) {
        auto rect=l.bounds.pixels(dpi);
        return glass.Present(dock,{base.x+rect.left,base.y+rect.top},dpi,m,l,{},palette);
    }
    ~Sample() {
        transition.Stop();
        rail.Clear();
        for (auto window: {pad,host,dock,windows[0],windows[1],windows[2]}) if (window) DestroyWindow(window);
        for (int i=0;i<3;++i) {
            if (previous[i]) SelectObject(cached[i],previous[i]);
            if (pictures[i]) DeleteObject(pictures[i]);
            if (cached[i]) DeleteDC(cached[i]);
        }
        if (old) SelectObject(dc,old);
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
        for (auto icon:icons) if (icon) DestroyIcon(icon);
    }
};

double percentile(std::vector<double> x,double value) {
    std::sort(x.begin(),x.end());
    return x.empty()?0.:x[std::min(x.size()-1,static_cast<size_t>(value*x.size()))];
}
double cpu() {
    FILETIME start{},exit{},kernel{},user{};
    GetProcessTimes(GetCurrentProcess(),&start,&exit,&kernel,&user);
    auto ticks=[](const auto& f){return ((ULONG64(f.dwHighDateTime)<<32)+f.dwLowDateTime);};
    return double(ticks(kernel)+ticks(user))*.0001;
}
int sweep(Sample& sample,int dpi) {
    FrameClock clock;
    clock.Refresh();
    DockMotion motion;
    auto l=sample.m.Dock();
    motion.SetBase(l,sample.m.width);
    auto base=l.bounds;
    const int samples=clock.Hz()*4;
    std::vector<double> intervals,cost;
    intervals.reserve(samples);
    cost.reserve(samples);
    auto last=Clock::now();
    auto start=last;
    motion.Aim(base.x+52,true,start);
    const auto c=cpu();
    clock.Request();
    int frames=0,submits=0;
    MSG msg{};
    while (clock.Next(msg)) {
        if (msg.message!=FrameClock::Pulse || msg.hwnd) {
            TranslateMessage(&msg); DispatchMessageW(&msg);
            continue;
        }
        const auto now=Clock::now();
        if (frames) intervals.push_back(std::chrono::duration<double,std::milli>(now-last).count());
        last=now;
        const double f=double(frames)/samples;
        if (f>.94) motion.Leave(true,now);
        else motion.Aim(base.x+base.w*.5-(base.w*.5-34)*std::cos(f*22.),true,now);
        if (motion.Tick(l,now)) {
            if (l.bounds.x+l.viewport.x!=base.x || l.bounds.y+l.viewport.y!=base.y ||
                l.viewport.w!=base.w || l.viewport.h!=base.h) return 12;
            if (!sample.draw(l,dpi)) return 13;
            ++submits;
        }
        cost.push_back(std::chrono::duration<double,std::milli>(Clock::now()-now).count());
        if (++frames>=samples && !motion.Active()) break;
        if (frames>samples*2) return 14;
        clock.Request();
    }
    const auto used=cpu()-c;
    const auto elapsed=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
    const auto slow=std::ranges::count_if(intervals,[&](double value){return value>1500./clock.Hz();});
    std::printf("{\"dpi\":%d,\"hz\":%d,\"frames\":%d,\"submits\":%d,\"elapsedMs\":%.2f,\"cpuMs\":%.2f,"
                "\"intervalMedianMs\":%.3f,\"interval95Ms\":%.3f,\"intervalMaxMs\":%.3f,\"late\":%zu,"
                "\"frameMedianMs\":%.3f,\"frame95Ms\":%.3f,\"frameMaxMs\":%.3f,\"bytes\":%zu}\n",
        dpi,clock.Hz(),frames,submits,elapsed,used,percentile(intervals,.5),percentile(intervals,.95),percentile(intervals,1.),
        static_cast<size_t>(slow),percentile(cost,.5),percentile(cost,.95),percentile(cost,1.),sample.glass.BufferBytes());
    return frames==samples && !clock.Pending()?0:15;
}
// 实际窗口、缩略图和计时器，输入来自固定切换序列。独立桌面不抢焦点，也不读取用户画面。
int rapid(Sample& s,int dpi) {
    FrameClock clock;
    const auto screen=s.m.displays.front();
    clock.Refresh(screen);
    const int logicalHeight=MulDiv(h,96,dpi);
    auto& rail=s.rail;
    auto& effect=rail.transition;
    auto layout=[&](int active) {
        for (int i=0;i<3;++i) {
            s.m.windows[i].isActive=active==i;
            s.m.windows[i].stageParked=s.m.windows[i].isMinimized=active!=i;
        }
        return s.m.Rail(true,screen,logicalHeight);
    };
    auto align=[&](const Layout& next,bool animate) {
        const auto box=next.bounds.pixels(dpi);
        const POINT at{s.base.x+box.left,s.base.y+box.top};
        rail.Sync(s.host,next,s.m,dpi,{},s.palette,at,animate);
        rail.Place(s.host,at,0);
        rail.AlignCards();
    };
    auto card=[&](const Layout& next,int index) {
        for (const auto& b:next.buttons) if (b.index==index) {
            auto r=PreviewArea(b.box).pixels(dpi);
            const auto box=next.bounds.pixels(dpi);
            OffsetRect(&r,s.base.x+box.left,s.base.y+box.top);
            return r;
        }
        return RECT{};
    };
    int active=0;
    ShowWindow(s.dock,SW_HIDE);
    for (int i=1;i<3;++i) ShowWindow(s.windows[i],SW_SHOWMINNOACTIVE);
    align(layout(active),false);
    if (rail.Count()!=2) return 41;
    DwmFlush();
    const auto handles=GetGuiResources(GetCurrentProcess(),GR_USEROBJECTS);
    constexpr int count=42;
    constexpr int delays[]={58,115,72,141,46,87,63,126,68,54,101,78};
    int redirects{},continuous{},triples{},submits{},frames{};
    std::vector<double> intervals,compose,redirect,paths,windows,rows;
    for (auto* list:{&intervals,&compose,&redirect,&paths,&windows,&rows}) list->reserve(512);
    double previousCost=0.,longestGap=0.,priorWork=0.;
    const auto start=Clock::now();
    auto due=start,last=start;
    const auto c=cpu();
    MSG message{};
    clock.Request();
    while (clock.Next(message)) {
        if (message.message!=FrameClock::Pulse || message.hwnd) {
            TranslateMessage(&message); DispatchMessageW(&message); continue;
        }
        auto now=Clock::now();
        auto ms=[](auto dt){return std::chrono::duration<double,std::milli>(dt).count();};
        if (frames) {
            intervals.push_back(ms(now-last));
            if (intervals.back()>longestGap) {
                longestGap=intervals.back();
                priorWork=previousCost;
            }
        }
        last=now;
        const bool switching=submits<count && now>=due;
        if (switching) {
            // 包括一步反向、隔一个应用返回、持续轮换。
            const int next=(active+((submits%5==1 || submits%7==3)?2:1))%3;
            const auto before=effect.Compositing();
            const auto dest=rail.Origin(s.windows[next]);
            const auto l=layout(next);
            const auto from=card(l,active);
            if (IsRectEmpty(&from) || IsRectEmpty(&dest)) return 42;
            std::array<Transition::Pose,3> shown{};
            for (int i=0;i<3;++i) shown[i]=effect.Visible(s.windows[i]);
            if (effect.Active()) ++redirects;
            if (!effect.Start(s.windows[active],from,s.windows[next],dest,{},&s.stage) ||
                !effect.Backed() || effect.Arriving()!=s.windows[next]) return 43;
            const auto mix=effect.Compositing();
            for (int i=0;i<3;++i) {
                const auto handle=s.windows[i];
                const auto after=effect.Visible(handle);
                if (std::ranges::count(mix.layers,handle,&Transition::Blend::Part::source)>1) return 44;
                if (!before.Opacity(handle)) continue;
                if (after.opacity!=shown[i].opacity || !EqualRect(&after.area,&shown[i].area)) return 45;
                ++continuous;
            }
            if (mix.Opacity(s.windows[0]) && mix.Opacity(s.windows[1]) && mix.Opacity(s.windows[2])) ++triples;
            rail.Handoff(mix);
            const auto activated=Clock::now();
            ShowWindow(s.windows[next],SW_SHOWNOACTIVATE);
            ShowWindow(s.windows[active],SW_SHOWMINNOACTIVE);
            const auto reflow=Clock::now();
            align(l,true);
            paths.push_back(ms(activated-now));
            windows.push_back(ms(reflow-activated));
            rows.push_back(ms(Clock::now()-reflow));
            active=next;
            due=now+std::chrono::milliseconds(delays[submits%std::size(delays)]);
            ++submits;
        } else {
            if (effect.Active()) effect.Tick(now);
            rail.Advance(s.host,now);
        }
        previousCost=ms(Clock::now()-now);
        (switching?redirect:compose).push_back(previousCost);
        ++frames;
        if (submits==count && !effect.Active() && !rail.Moving()) break;
        if (ms(Clock::now()-start)>12000.) return 46;
        clock.Request();
    }
    const auto elapsed=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
    const auto used=cpu()-c;
    const auto slow=std::ranges::count_if(intervals,[&](double value){return value>1500./clock.Hz();});
    const int delta=int(GetGuiResources(GetCurrentProcess(),GR_USEROBJECTS))-int(handles);
    std::printf("{\"dpi\":%d,\"hz\":%d,\"switches\":%d,\"redirects\":%d,\"continuous\":%d,\"triples\":%d,"
                "\"frames\":%d,\"elapsedMs\":%.1f,\"cpuMs\":%.2f,\"median\":%.3f,\"p95\":%.3f,\"max\":%.3f,"
                "\"late\":%zu,\"compose95\":%.3f,\"redirect95\":%.3f,\"userDelta\":%d,\"pending\":%d,"
                "\"priorWork\":%.3f,\"redirectMax\":%.3f,\"path95\":%.3f,\"fixture95\":%.3f,\"rows95\":%.3f}\n",
        dpi,clock.Hz(),submits,redirects,continuous,triples,frames,elapsed,used,percentile(intervals,.5),
        percentile(intervals,.95),percentile(intervals,1.),size_t(slow),percentile(compose,.95),
        percentile(redirect,.95),delta,clock.Pending(),priorWork,percentile(redirect,1.),
        percentile(paths,.95),percentile(windows,.95),percentile(rows,.95));
    return submits==count && redirects>=count-3 && continuous>=count && triples>0 &&
           !clock.Pending() && !effect.Active() && !rail.Moving() && delta<=2?0:47;
}
int check(std::wstring_view mode) {
    if (mode==L"--rapid" || mode==L"--rapid-double") {
        Sample s;
        const int scale=mode==L"--rapid"?96:192;
        return s.setup(true,96,scale)?rapid(s,scale):40;
    }
    const bool late=mode==L"--switch-late";
    bool preview=mode==L"--preview" || mode==L"--switch" || late;
    int dpi=mode==L"--double"?192:96;
    Sample s;
    if (!s.setup(preview,dpi)) return 4;
    if (!preview) return sweep(s,dpi);
    s.draw(s.m.Dock(1,3),96);
    DwmFlush();
    if (mode==L"--switch" || late) {
        const auto to=s.rail.Origin(s.windows[2]);
        ShowWindow(s.windows[1],SW_SHOWMINNOACTIVE);
        s.m.windows[2].isActive=true;
        auto l=s.m.Rail(true,s.m.displays.front(),h-72);
        s.rail.Sync(s.host,l,s.m,96,{},s.palette);
        s.rail.Place(s.host,{s.base.x+l.bounds.x,s.base.y+l.bounds.y},0);
        const auto from=s.rail.Origin(s.windows[0]);
        if (late) ShowWindow(s.windows[2],SW_SHOWMINNOACTIVE);
        if (!s.transition.Start(s.windows[0],from,s.windows[2],to,{},&s.stage) || !s.transition.Backed()) return 5;
        const auto began=Clock::now();
        if (late) {
            ShowWindow(s.windows[2],SW_SHOWNOACTIVATE);
            SetWindowPos(s.windows[2],nullptr,s.base.x+270,s.base.y+30,550,374,SWP_NOZORDER|SWP_NOACTIVATE);
            UpdateWindow(s.windows[2]);
            DwmFlush();
        }
        if (!s.transition.Tick(began+std::chrono::milliseconds(late?190:94))) return 6;
        s.rail.Handoff(s.windows[0],s.transition.Outgoing().opacity,s.windows[2],s.transition.Incoming().opacity);
    }
    SetTimer(s.pad,1,mode==L"--preview"?23000:11500,nullptr);
    MSG msg{};
    while(GetMessageW(&msg,nullptr,0,0)>0) {
        if (msg.message==WM_TIMER && msg.hwnd==s.pad) break;
        TranslateMessage(&msg);DispatchMessageW(&msg);
    }
    return 0;
}
}
int wmain(int argc,wchar_t** argv) {
    if (argc!=2) return 1;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HDESK temporary{},previous{};
    if (!wcscmp(argv[1],L"--rapid") || !wcscmp(argv[1],L"--rapid-double")) {
        previous=GetThreadDesktop(GetCurrentThreadId());
        const auto name=L"Lume.Motion.Test."+std::to_wstring(GetCurrentProcessId());
        temporary=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
        if (!temporary || !SetThreadDesktop(temporary)) return 39;
    }
    auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token,&input,nullptr)!=Gdiplus::Ok) return 2;
    auto result=check(argv[1]);
    Gdiplus::GdiplusShutdown(token);
    if (SUCCEEDED(com)) CoUninitialize();
    if (temporary) {
        SetThreadDesktop(previous);
        CloseDesktop(temporary);
    }
    return result;
}
