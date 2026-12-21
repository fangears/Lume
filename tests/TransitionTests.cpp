#include "src/Motion.h"
#include "Services/GlassSource.h"

#include <cstdio>
#include <cstdlib>
#include <source_location>
#include <string_view>

namespace {
using namespace lume;
using namespace std::chrono_literals;

void ExpectFrame(bool condition,std::source_location where=std::source_location::current()) {
    if (condition) return;
    std::fprintf(stderr,"转场测试失败，第 %u 行。\n",where.line());
    std::abort();
}

// 仅使用本进程创建的透明窗口，所有时间由测试直接推进。
struct Fixture {
    HWND window{};
    explicit Fixture(RECT area,DWORD style=WS_POPUP|WS_MINIMIZEBOX) {
        window=CreateWindowExW(WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,
            L"STATIC",L"",style,area.left,area.top,area.right-area.left,area.bottom-area.top,
            nullptr,nullptr,nullptr,nullptr);
        ExpectFrame(window && SetLayeredWindowAttributes(window,0,0,LWA_ALPHA));
        ShowWindow(window,SW_SHOWNA);
    }
    void Close() { if (window) DestroyWindow(window); window=nullptr; }
    ~Fixture() { Close(); }
};

LONG width(Transition::Pose pose) { return pose.area.right-pose.area.left; }

void CheckPaths() {
    using Path=Transition::Path;
    const RECT full{264,72,1544,792},top{12,290,172,380},bottom{12,410,172,500};
    const Path retreat{full,top,{0,-28},255};
    for (const bool paired:{false,true}) {
        const Path grow{bottom,full,{0,28},static_cast<BYTE>(paired?0:210)};
        auto old=retreat.Sample(-1.,false,paired),next=grow.Sample(-1.,true,paired);
        ExpectFrame(EqualRect(&old.area,&full) && EqualRect(&next.area,&bottom));
        ExpectFrame(old.opacity==255 && next.opacity==grow.initial);
        for (int i=1;i<=100;++i) {
            const auto out=retreat.Sample(i*.01,false,paired),in=grow.Sample(i*.01,true,paired);
            ExpectFrame(width(out)<=width(old) && width(in)>=width(next));
            ExpectFrame(out.opacity<=old.opacity && out.area.bottom>out.area.top && in.area.bottom>in.area.top);
            // 文字交错经过时两张缩略图均为实体，直至贴近目标才淡出。
            if (i>=24 && i<=70) ExpectFrame(out.opacity==255 && in.opacity==255);
            if (i>=70 && out.opacity<255) ExpectFrame(width(out)<=184);
            if (i>=70 && i<100) ExpectFrame(in.opacity==255);
            old=out;
            next=in;
        }
        ExpectFrame(!old.opacity && !next.opacity && EqualRect(&old.area,&top) && EqualRect(&next.area,&full));
        // 首帧不猛缩，在四分之一处保留约三分之二宽度，随后加速。
        const auto quarter=width(retreat.Sample(.25,false,paired));
        ExpectFrame(quarter>800 && quarter<900);
        ExpectFrame(width(retreat.Sample(.05,false,paired))>1200);
        ExpectFrame(width(retreat.Sample(.50,false,paired))<450);
        ExpectFrame(width(grow.Sample(.90,true,paired))>=1272);
    }
    const auto partial=retreat.Sample(.82,false,true);
    const Path interrupted{partial.area,full,{0,-18},partial.opacity,true};
    const auto first=interrupted.Sample(0.,true,true);
    ExpectFrame(first.opacity>0 && first.opacity<255 && first.opacity==partial.opacity);
    ExpectFrame(EqualRect(&first.area,&partial.area) && width(interrupted.Sample(.05,true,true))>width(first));
}

BOOL CALLBACK FirstSecondary(HMONITOR monitor,HDC,LPRECT,LPARAM data) {
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(monitor,&info) || (info.dwFlags&MONITORINFOF_PRIMARY)) return TRUE;
    *reinterpret_cast<RECT*>(data)=info.rcMonitor;
    return FALSE;
}
} // namespace

void TestTransition() {
    using namespace lume;
    using namespace std::chrono_literals;
    CheckPaths();
    constexpr auto end=std::chrono::milliseconds(Transition::pairedMs+1);
    Transition effect;
    ExpectFrame(!effect.Active() && !effect.Tick(Clock::now()));
    ExpectFrame(!effect.Start(nullptr,{},false) && !effect.Start(nullptr,{},nullptr,{}));
    BOOL composition{};
    if (FAILED(DwmIsCompositionEnabled(&composition)) || !composition) return;
    MONITORINFO info{sizeof(info)};
    ExpectFrame(GetMonitorInfoW(MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY),&info)!=FALSE);
    const auto r=info.rcMonitor;
    const LONG x=r.left+12,y=r.top+12;
    const RECT a{x+132,y+80,x+532,y+320},b{x+112,y+56,x+512,y+296};
    const RECT left{x,y,x+100,y+60},right{x,y+326,x+100,y+386};
    Fixture first(a),second(b);
    ExpectFrame(!effect.Start(first.window,left,first.window,right));
    ExpectFrame(effect.Start(first.window,left,second.window,right));
    const auto start=Clock::now();
    const auto full=effect.Outgoing();
    ExpectFrame(full.opacity>=240 && width(full)>100 && effect.Incoming().opacity==0);
    ExpectFrame(effect.Tick(start+98ms));
    const auto retreat=effect.Outgoing(),grow=effect.Incoming();
    ExpectFrame(width(retreat)<width(full) && width(retreat)>0 && retreat.opacity==255);
    ExpectFrame(width(grow)>0 && grow.opacity==255);
    // 反向切换必须从刚显示的位置起步。
    ExpectFrame(effect.Start(second.window,right,first.window,left));
    const auto reverse=effect.Outgoing();
    ExpectFrame(EqualRect(&grow.area,&reverse.area) && grow.opacity==reverse.opacity);
    const auto returnTrip=effect.Incoming();
    ExpectFrame(EqualRect(&retreat.area,&returnTrip.area) && retreat.opacity==returnTrip.opacity);
    ExpectFrame(!effect.Tick(Clock::now()+end) && !effect.Active());
    RECT current{};
    ExpectFrame(GetWindowRect(first.window,&current) && EqualRect(&a,&current));
    ExpectFrame(GetWindowRect(second.window,&current) && EqualRect(&b,&current));

    // 入场尚未开始就反向，不应凭空插入第二个全尺寸窗口。
    ExpectFrame(effect.Start(first.window,left,second.window,right));
    ExpectFrame(effect.Start(second.window,right,first.window,left));
    const auto instant=effect.Incoming();
    ExpectFrame(!effect.Outgoing().opacity && instant.opacity==full.opacity && EqualRect(&instant.area,&full.area));
    effect.Stop();
    // 两条轨迹实际交叠时，也不应出现两层半透明内容。
    ExpectFrame(effect.Start(first.window,left,second.window,left));
    ExpectFrame(effect.Tick(Clock::now()+112ms));
    const auto back=effect.Outgoing(),front=effect.Incoming();
    ExpectFrame(IntersectRect(&current,&back.area,&front.area) && back.opacity==255 && front.opacity==255);
    effect.Stop();

    ExpectFrame(effect.Start(first.window,left,true));
    ExpectFrame(effect.Outgoing().opacity && !effect.Incoming().opacity);
    ExpectFrame(!effect.Tick(Clock::now()+std::chrono::milliseconds(Transition::collapseMs)));
    effect.Stop();
    effect.Stop();
    ExpectFrame(effect.Start(second.window,{-90000,0,-89900,100},false));
    const auto fallback=effect.Incoming();
    ExpectFrame(IntersectRect(&current,&r,&fallback.area)!=FALSE);
    ExpectFrame(!effect.Tick(Clock::now()+std::chrono::milliseconds(Transition::expandMs)));

    const RECT cached{x+168,y+40,x+543,y+276};
    ExpectFrame(effect.Start(first.window,left,nullptr,{},cached));
    const auto live=effect.Outgoing();
    ExpectFrame(EqualRect(&full.area,&live.area));
    effect.Stop();
    ShowWindow(first.window,SW_SHOWMINNOACTIVE);
    ExpectFrame(effect.Start(first.window,left,second.window,right,cached));
    const auto remembered=effect.Outgoing();
    ExpectFrame(EqualRect(&remembered.area,&cached) && remembered.opacity==255 && IsIconic(first.window));
    ExpectFrame(effect.Tick(Clock::now()+120ms) && IsIconic(first.window));
    effect.Stop();
    ExpectFrame(effect.Start(first.window,left,nullptr,{},RECT{-90000,0,-89800,200}));
    const auto restored=effect.Outgoing();
    ExpectFrame(EqualRect(&restored.area,&full.area));
    effect.Stop();
    ExpectFrame(IsIconic(first.window) && effect.Start(first.window,left,false));
    ExpectFrame(effect.Tick(Clock::now()+110ms) && IsIconic(first.window));
    effect.Stop();
    ShowWindow(first.window,SW_SHOWNOACTIVATE);
    {
        Fixture framed(a,WS_OVERLAPPEDWINDOW);
        RECT visible{};
        ExpectFrame(SUCCEEDED(DwmGetWindowAttribute(framed.window,DWMWA_EXTENDED_FRAME_BOUNDS,&visible,sizeof(visible))));
        ShowWindow(framed.window,SW_SHOWMINNOACTIVE);
        ExpectFrame(IsIconic(framed.window) && effect.Start(framed.window,left,true));
        const auto recovered=effect.Outgoing();
        ExpectFrame(EqualRect(&recovered.area,&visible));
        effect.Stop();
    }
    RECT side{};
    EnumDisplayMonitors(nullptr,nullptr,FirstSecondary,reinterpret_cast<LPARAM>(&side));
    if (!IsRectEmpty(&side)) {
        Fixture other({side.left+8,side.top+8,side.left+328,side.top+188});
        ExpectFrame(effect.Start(first.window,left,other.window,right));
        const auto local=effect.Incoming();
        ExpectFrame(!effect.Outgoing().opacity && local.opacity && IntersectRect(&current,&side,&local.area));
        effect.Stop();
        ShowWindow(other.window,SW_SHOWMINNOACTIVE);
        ExpectFrame(effect.Start(other.window,right,nullptr,{},cached));
        const auto localOut=effect.Outgoing();
        ExpectFrame(IntersectRect(&current,&side,&localOut.area) && EqualRect(&current,&localOut.area));
        ExpectFrame(effect.Tick(Clock::now()+120ms));
        const auto halfway=effect.Outgoing();
        ExpectFrame(IntersectRect(&current,&side,&halfway.area) && EqualRect(&current,&halfway.area));
        effect.Stop();
    }

    GlassBand cover{r,8,90,160,std::vector<std::uint32_t>(90*160,0xff153d65)};
    {
        Fixture third({x+195,y+57,x+595,y+297});
        const RECT low{x,y+420,x+100,y+480};
        ExpectFrame(effect.Start(first.window,left,second.window,right,{},&cover));
        ExpectFrame(effect.Tick(Clock::now()+106ms));
        auto oldA=effect.Visible(first.window),oldB=effect.Visible(second.window);
        ExpectFrame(oldA.opacity==255 && oldB.opacity==255);
        ExpectFrame(effect.Start(second.window,right,third.window,low,{},&cover));
        auto a0=effect.Visible(first.window),b0=effect.Visible(second.window);
        ExpectFrame(EqualRect(&a0.area,&oldA.area) && EqualRect(&b0.area,&oldB.area));
        ExpectFrame(a0.opacity==oldA.opacity && b0.opacity==oldB.opacity);
        ExpectFrame(effect.Duration()<Transition::pairedMs);
        const auto flipped=Clock::now();
        ExpectFrame(effect.Tick(flipped+5ms));
        // 从展开到收起，首个小时间片先减速，不能在点击瞬间反向跳变。
        ExpectFrame(width(effect.Outgoing())>=width(b0));
        ExpectFrame(effect.Tick(flipped+58ms));
        auto a1=effect.Visible(first.window),b1=effect.Visible(second.window),c1=effect.Visible(third.window);
        ExpectFrame(a1.opacity && b1.opacity && c1.opacity && width(a1)<width(a0));
        ExpectFrame(effect.Compositing().Opacity(first.window)==a1.opacity);
        ExpectFrame(effect.SetLanding(first.window,low));
        ExpectFrame(effect.Tick(flipped+58ms));
        auto corrected=effect.Visible(first.window);
        ExpectFrame(EqualRect(&a1.area,&corrected.area));
        // 从仍在退场的旧轨迹切回来，三张图都要延续各自的最后一帧。
        ExpectFrame(effect.Start(third.window,low,first.window,left,{},&cover));
        for (auto [source,before]:{std::pair{first.window,a1},std::pair{second.window,b1},std::pair{third.window,c1}}) {
            auto now=effect.Visible(source);
            ExpectFrame(EqualRect(&before.area,&now.area) && before.opacity==now.opacity);
            const auto mix=effect.Compositing();
            ExpectFrame(std::ranges::count(mix.layers,source,&Transition::Blend::Part::source)==1);
        }
        ExpectFrame(!effect.Tick(Clock::now()+end));
        ExpectFrame(!effect.Compositing().Opacity(first.window));
        // 窗口枚举来不及更新时，接住当前实际展开的画面，避免从过期的前台全尺寸起步。
        ExpectFrame(effect.Start(first.window,left,second.window,right,{},&cover));
        ExpectFrame(effect.Tick(Clock::now()+117ms));
        auto actual=effect.Incoming();
        ExpectFrame(effect.Start(first.window,left,third.window,low,{},&cover));
        auto leavingNow=effect.Outgoing();
        ExpectFrame(effect.Departing()==second.window && EqualRect(&leavingNow.area,&actual.area));
        first.Close();
        ExpectFrame(effect.Tick(Clock::now()+50ms) && !effect.Visible(first.window).opacity);
        effect.Stop();
        Fixture renewed(a);
        std::swap(first.window,renewed.window);
        const auto handles=GetGuiResources(GetCurrentProcess(),GR_USEROBJECTS);
        const HWND list[]{first.window,second.window,third.window};
        const RECT cards[]{left,right,low};
        for (int i=0;i<96;++i) {
            const int prev=i%3,next=(i+1)%3;
            const auto before=effect.Visible(list[prev]);
            ExpectFrame(effect.Start(list[prev],cards[prev],list[next],cards[next],{},&cover));
            const auto after=effect.Outgoing();
            if (before.opacity) ExpectFrame(EqualRect(&before.area,&after.area) && before.opacity==after.opacity);
            ExpectFrame(effect.Tick(Clock::now()+std::chrono::milliseconds(42+(i*17)%127)));
            ExpectFrame(effect.Backed() && effect.Arriving()==list[next]);
        }
        ExpectFrame(!effect.Tick(Clock::now()+end) && !effect.Backed());
        ExpectFrame(GetGuiResources(GetCurrentProcess(),GR_USEROBJECTS)<=handles+2);
    }
    ExpectFrame(Transition::BackgroundOpacity(0,true)==255 && !Transition::BackgroundOpacity(1,true));
    for (int percent=1;percent<=100;++percent) for (bool paired:{false,true})
        ExpectFrame(Transition::BackgroundOpacity(percent*.01,paired)<=Transition::BackgroundOpacity((percent-1)*.01,paired));
    ExpectFrame(effect.Start(first.window,left,second.window,right,{},&cover) && effect.Backed());
    ExpectFrame(effect.Tick(Clock::now()+110ms) && effect.Backed());
    // 旧版从第 59% 帧就开始透出真实窗口，最后约 70 毫秒内会有两份标题栏。
    ExpectFrame(effect.Tick(Clock::now()+245ms) && effect.Backed() && effect.Incoming().opacity==255);
    ExpectFrame(effect.Tick(Clock::now()+277ms) && effect.Backed() && effect.Incoming().opacity==255);
    effect.Stop();
    {
        auto contains=[](const RECT& outer,const RECT& inner) {
            RECT common{};
            return IntersectRect(&common,&outer,&inner) && EqualRect(&common,&inner);
        };
        Fixture growing(b);
        ShowWindow(growing.window,SW_SHOWMINNOACTIVE);
        ExpectFrame(effect.Start(first.window,left,growing.window,right,{},&cover));
        const auto began=Clock::now();
        ExpectFrame(effect.Backed() && contains(effect.CoveredArea(),a));
        // 复现还原后应用修正高度，真实顶边与底边均落在原始预测之外。
        ShowWindow(growing.window,SW_SHOWNOACTIVATE);
        const RECT expanded{x+104,y+24,x+584,y+369};
        ExpectFrame(SetWindowPos(growing.window,HWND_TOPMOST,expanded.left,expanded.top,480,345,
                                 SWP_NOACTIVATE)!=FALSE);
        auto coveredAbove=[&] {
            auto probe=growing.window;
            for (int i=0;i<96 && (probe=GetWindow(probe,GW_HWNDPREV));++i) {
                DWORD pid{};
                GetWindowThreadProcessId(probe,&pid);
                if (pid!=GetCurrentProcessId()) continue;
                wchar_t name[64]{};
                if (GetClassNameW(probe,name,64) && std::wstring_view(name)==L"Lume.Transition" &&
                    IsWindowVisible(probe) && (GetWindowLongPtrW(probe,GWL_EXSTYLE)&WS_EX_TOPMOST)) return true;
            }
            return false;
        };
        for (int ms:{28,62,120,163,192,235,260,274}) {
            ExpectFrame(effect.Tick(began+std::chrono::milliseconds(ms)));
            const auto target=effect.TargetFrame();
            ExpectFrame(coveredAbove());
            ExpectFrame(EqualRect(&target,&expanded) && contains(effect.CoveredArea(),expanded));
            ExpectFrame(contains(effect.CoveredArea(),a));
            if (ms>=120) ExpectFrame(effect.Incoming().opacity==255);
        }
        const auto large=effect.Incoming();
        ExpectFrame(std::abs(large.area.bottom-expanded.bottom)<=2);
        ExpectFrame(effect.Start(growing.window,right,first.window,left,{},&cover));
        const auto reversed=effect.Outgoing();
        ExpectFrame(EqualRect(&large.area,&reversed.area) && effect.Backed());
        effect.Stop();
        // 半途重新排版时，新矩形要立即被遮挡，运动画面在同一时刻不能跳变。
        ExpectFrame(effect.Start(first.window,left,growing.window,right,{},&cover));
        const auto half=Clock::now()+133ms;
        ExpectFrame(effect.Tick(half));
        const auto mid=effect.Incoming().area;
        const RECT late{x+50,y+16,x+643,y+428};
        ExpectFrame(SetWindowPos(growing.window,nullptr,late.left,late.top,593,412,
                                 SWP_NOACTIVATE|SWP_NOZORDER)!=FALSE);
        ExpectFrame(effect.Tick(half));
        const auto same=effect.Incoming().area;
        ExpectFrame(EqualRect(&mid,&same) && contains(effect.CoveredArea(),late));
        ExpectFrame(effect.Tick(half+143ms));
        const auto landed=effect.Incoming().area;
        ExpectFrame(std::abs(landed.right-late.right)<=2 && std::abs(landed.bottom-late.bottom)<=2);
        effect.Stop();
        ExpectFrame(effect.Start(first.window,left,nullptr,{},{},&cover) && effect.Backed());
        ExpectFrame(effect.Tick(Clock::now()+142ms) && effect.Backed() && contains(effect.CoveredArea(),a));
        ExpectFrame(!effect.Tick(Clock::now()+250ms) && !effect.Backed());
    }
    if (!IsRectEmpty(&side)) {
        Fixture other({side.left+10,side.top+12,side.left+330,side.top+204});
        ExpectFrame(effect.Start(nullptr,{},other.window,{}, {},&cover) && !effect.Backed());
        auto secondCover=cover;
        secondCover.monitor=side;
        ExpectFrame(effect.Start(nullptr,{},other.window,{}, {},&secondCover) && effect.Backed());
        effect.Stop();
    }
    const DWORD objects=GetGuiResources(GetCurrentProcess(),GR_USEROBJECTS);
    for (int i=0;i<20;++i) {
        ExpectFrame(effect.Start(first.window,left,second.window,right,{},&cover) && effect.Backed());
        ExpectFrame(effect.Tick(Clock::now()+74ms));
        ExpectFrame(effect.Start(second.window,right,first.window,left,{},&cover) && effect.Backed());
        ExpectFrame(effect.Tick(Clock::now()+80ms));
        ExpectFrame(!effect.Tick(Clock::now()+end));
    }
    ExpectFrame(GetGuiResources(GetCurrentProcess(),GR_USEROBJECTS)<=objects+2);
    ExpectFrame(effect.Start(first.window,left,second.window,right));
    first.Close();
    ExpectFrame(effect.Tick(Clock::now()+100ms) && !effect.Outgoing().opacity && effect.Incoming().opacity);
    second.Close();
    ExpectFrame(!effect.Tick(Clock::now()+110ms) && !effect.Active());

    // 贴底窗口双向切换：缩略图绘制范围不能越过工作区底边（程序坞/任务栏区），
    // 且隐藏原生任务栏时底部遮罩延伸至屏底同时宿主稳居壳窗口正下方。
    {
        const auto work=info.rcWork;
        const RECT fullWork{work.left+186,work.top,work.right,work.bottom};
        const RECT topCard{work.left+6,work.top+40,work.left+166,work.top+130};
        const RECT lowCard{work.left+6,work.bottom-140,work.left+166,work.bottom-50};
        Fixture maxA(fullWork),maxB(fullWork);
        HWND mockDock=CreateWindowExW(WS_EX_TOPMOST|WS_EX_NOACTIVATE|WS_EX_TRANSPARENT|WS_EX_TOOLWINDOW|WS_EX_LAYERED,
            L"STATIC",L"",WS_POPUP,work.left+200,work.bottom-40,300,40,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        ExpectFrame(mockDock && SetLayeredWindowAttributes(mockDock,0,0,LWA_ALPHA));
        ShowWindow(mockDock,SW_SHOWNOACTIVATE);
        ExpectFrame(effect.Start(maxA.window,lowCard,maxB.window,topCard,{},&cover,mockDock,true));
        const auto began=Clock::now();
        if (work.bottom<r.bottom) ExpectFrame(effect.CoveredArea().bottom==r.bottom);
        // 验证转场宿主在 Z 序上严格位于 mockDock 之下。
        bool hostBelowDock=false;
        for (HWND probe=GetWindow(mockDock,GW_HWNDNEXT);probe;probe=GetWindow(probe,GW_HWNDNEXT))
            if (probe==effect.HostWindow()) {hostBelowDock=true;break;}
        ExpectFrame(hostBelowDock);
        for (int ms=16;ms<Transition::pairedMs;ms+=24) {
            ExpectFrame(effect.Tick(began+std::chrono::milliseconds(ms)));
            const auto outDraw=effect.ClippedOutgoing(),inDraw=effect.ClippedIncoming();
            if (!IsRectEmpty(&outDraw)) ExpectFrame(outDraw.bottom<=work.bottom && outDraw.top>=work.top);
            if (!IsRectEmpty(&inDraw)) ExpectFrame(inDraw.bottom<=work.bottom && inDraw.top>=work.top);
        }
        effect.Stop();
        DestroyWindow(mockDock);
    }

    // M1-2：1:1 原生分辨率转场底图与跨屏负坐标源矩形零漂移验证。
    {
        const RECT negScreen{-2560,-360,0,1080};
        const SIZE nativeSize{2560,1440};
        const RECT sub{-1800,-120,-420,900};
        const auto exact=Transition::SourceRect(negScreen,nativeSize,sub);
        ExpectFrame(exact.left==760 && exact.top==240 && exact.right==2140 && exact.bottom==1260);
        ExpectFrame((exact.right-exact.left)==(sub.right-sub.left) && (exact.bottom-exact.top)==(sub.bottom-sub.top));
        // 超过 512 宽/高的 1:1 真实显示器底图必须被 Transition::Cover 接受，且源矩形与覆盖区完全 1:1 对齐。
        const int monW=r.right-r.left,monH=r.bottom-r.top;
        if (monW>0 && monH>0 && monW<=4096 && monH<=4096) {
            Fixture nativeA(a),nativeB(b);
            GlassBand nativeCover{r,1,monH,monW,std::vector<std::uint32_t>(static_cast<size_t>(monW)*monH,0xff1e3a5f)};
            ExpectFrame(effect.Start(nativeA.window,left,nativeB.window,right,{},&nativeCover) && effect.Backed());
            const auto cov=effect.CoveredArea();
            const auto src=effect.CoveredSource();
            ExpectFrame(src.left==cov.left-r.left && src.top==cov.top-r.top &&
                        src.right==cov.right-r.left && src.bottom==cov.bottom-r.top);
            effect.Stop();
        }
    }
}
