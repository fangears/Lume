#include "Services/BarSpace.h"
#include "Services/ShellVisibility.h"
#include <shellapi.h>
#include <shellscalingapi.h>
#include <dwmapi.h>
#include <algorithm>
#include <cstdio>
#include <map>
#include <stdexcept>

// 只创建进程内不可见的占位窗口。外壳登记和其他应用均为内存数据。
namespace mock {
struct Slot {UINT edge{99};RECT rect{};};
std::map<HWND,Slot> slots;
HMONITOR monitor=reinterpret_cast<HMONITOR>(UINT_PTR{1});
HMONITOR secondary=reinterpret_cast<HMONITOR>(UINT_PTR{2});
HWND anchor=reinterpret_cast<HWND>(UINT_PTR{3});
RECT screen{0,0,1920,1080};
RECT baseline{0,0,1920,1032};
RECT other{1920,-120,4480,1320};
RECT inset{},handover{};
ULONGLONG tick=200;
UINT refused=98;
bool stale=false,includeSelf=false,deny=false,denyElevated=false;
unsigned edits=0,insets=0,denials=0;
struct App {
    RECT rect{},next{};
    LONG border{};
    bool zoomed{},iconic{},cloaked{};
    unsigned moves{},generation{};
    RECT Visible() const {
        auto result=rect;
        InflateRect(&result,-border,-border);
        return result;
    }
};
std::vector<App> apps;
bool Same(RECT a,RECT b){return EqualRect(&a,&b)!=FALSE;}
void Require(bool check,const char* what){if(!check) throw std::runtime_error(what);}
void Describe(RECT r) {std::fprintf(stderr," [%ld,%ld,%ld,%ld]",r.left,r.top,r.right,r.bottom);}
void Check(RECT got,RECT expected,const char* name) {
    if (Same(got,expected)) return;
    std::fprintf(stderr,"%s\ngot ",name);Describe(got);std::fprintf(stderr," expected ");Describe(expected);
    std::fprintf(stderr,"\n");
    throw std::runtime_error(name);
}
void Reset() {
    Require(slots.empty(),"leaked appbar");
    Require(IsRectEmpty(&inset),"leaked shell inset");
    Require(IsRectEmpty(&handover),"old work area never queried");
    auto outer=baseline;
    InflateRect(&outer,8,8);
    RECT ordinary=baseline;
    ordinary.right-=100;
    apps={App{outer,{},8,true},App{baseline},App{screen},App{ordinary},App{baseline,{},0,true,true},App{baseline,{},0,true,false,true}};
    stale=includeSelf=deny=denyElevated=false;
    refused=98;
    edits=insets=denials=0;
}
HMONITOR Area(const RECT* rect,DWORD){return rect->left>=other.left?secondary:monitor;}
RECT Work(HWND except=nullptr,HMONITOR screenId=monitor) {
    auto r=screenId==monitor?baseline:other;
    for(auto [h,s]:slots) {
        if(h==except || Area(&s.rect,0)!=screenId) continue;
        if(s.edge==ABE_LEFT) r.left=s.rect.right;
        if(s.edge==ABE_RIGHT) r.right=s.rect.left;
        if(s.edge==ABE_TOP) r.top=s.rect.bottom;
        if(s.edge==ABE_BOTTOM) r.bottom=s.rect.top;
    }
    if(!IsRectEmpty(&inset) && Area(&inset,0)==screenId) {
        if(inset.left==r.left) r.left=inset.right;
        else if(inset.right==r.right) r.right=inset.left;
    }
    return r;
}
UINT_PTR Bar(UINT msg,PAPPBARDATA data) {
    const auto window=data->hWnd;
    switch(msg) {
        case ABM_GETTASKBARPOS: data->uEdge=ABE_BOTTOM;data->rc={0,1032,1920,1080};return 1;
        case ABM_NEW:return slots.try_emplace(window).second;
        case ABM_QUERYPOS: data->rc=Work(includeSelf?nullptr:window,Area(&data->rc,0));return 1;
        case ABM_SETPOS:
            if(data->uEdge==refused) {++denials;return 0;}
            if(!slots.contains(window)) return 0;
            slots.at(window)={data->uEdge,data->rc};
            ++edits;
            return 1;
        case ABM_WINDOWPOSCHANGED:return 1;
        case ABM_REMOVE:return slots.erase(window);
    }
    return 0;
}
BOOL Info(HMONITOR s,MONITORINFO* info){
    if(s==secondary) {
        info->rcWork=Work(nullptr,secondary);info->rcMonitor=other;info->dwFlags=0;
        return TRUE;
    }
    if(s!=monitor)return FALSE;
    info->rcWork=stale?baseline:Work();info->rcMonitor=screen;info->dwFlags=MONITORINFOF_PRIMARY;
    if (!IsRectEmpty(&handover)) {
        info->rcWork=handover;
        handover={};
    }
    return TRUE;
}
HMONITOR Point(POINT,DWORD){return monitor;}
HRESULT Dpi(HMONITOR s,MONITOR_DPI_TYPE,UINT* x,UINT* y) {
    Require(s==secondary,"unexpected monitor scaling request");
    *x=*y=144;
    return S_OK;
}
HMONITOR ScreenFor(HWND,DWORD){return monitor;}
BOOL Windows(WNDENUMPROC action,LPARAM p) {
    for (auto& app:apps) if(!action(reinterpret_cast<HWND>(&app),p)) return FALSE;
    return TRUE;
}
App* Lookup(HWND h){
    for(auto& app:apps) if(h==reinterpret_cast<HWND>(&app)) return &app;
    return nullptr;
}
App& Get(HWND h){auto app=Lookup(h);Require(app!=nullptr,"accessed unsimulated window");return *app;}
DWORD Identity(HWND h,DWORD* pid){*pid=GetCurrentProcessId()+1;return 2024+Get(h).generation;}
BOOL Visible(HWND h){Get(h);return TRUE;}
BOOL Iconic(HWND h){return Get(h).iconic;}
BOOL Zoomed(HWND h){return Get(h).zoomed;}
BOOL Hung(HWND h){Get(h);return FALSE;}
HWND Owner(HWND h,UINT){Get(h);return nullptr;}
ULONGLONG Now(){return tick;}
HWND Native(LPCWSTR,LPCWSTR){return nullptr;}
BOOL Bounds(HWND h,RECT* out){*out=Get(h).rect;return TRUE;}
LONG_PTR Style(HWND h,int index) {
    if (!Lookup(h)) return GetWindowLongPtrW(h,index);
    if(index==GWL_STYLE)return WS_VISIBLE|WS_THICKFRAME|WS_MAXIMIZEBOX;
    return 0;
}
HRESULT Attribute(HWND h,DWORD attr,void* v,DWORD) {
    auto& app=Get(h);
    if(attr==DWMWA_EXTENDED_FRAME_BOUNDS)*reinterpret_cast<RECT*>(v)=app.Visible();
    else *reinterpret_cast<DWORD*>(v)=app.cloaked;
    return S_OK;
}
BOOL Position(HWND h,HWND, int x,int y,int w,int height, UINT flags) {
    auto a=Lookup(h);
    if (!a) {Require(slots.contains(h),"unexpected placeholder");return TRUE;}
    if(deny)return FALSE;
    if(denyElevated){SetLastError(ERROR_ACCESS_DENIED);return FALSE;}
    Require((flags&(SWP_NOACTIVATE|SWP_ASYNCWINDOWPOS))==(SWP_NOACTIVATE|SWP_ASYNCWINDOWPOS),"changed activation or synchronous");
    a->next={x,y,x+w,y+height};++a->moves;return TRUE;
}
void Flush(){for(auto& a:apps)if(!IsRectEmpty(&a.next)){a.rect=a.next;a.next={};}}
}
namespace lume {
bool ShellVisibility::Inset(HWND owner,HMONITOR screenId,LONG width,bool right){
    using namespace mock;
    Require(owner==anchor && (screenId==monitor || screenId==secondary),"unexpected shell inset");
    inset={};
    if(width) {
        inset=Work(nullptr,screenId);
        if(right) inset.left=inset.right-width;
        else inset.right=inset.left+width;
        ++insets;
    }
    return true;
}
}
#define SHAppBarMessage mock::Bar
#define GetDpiForMonitor mock::Dpi
#define GetMonitorInfoW mock::Info
#define MonitorFromPoint mock::Point
#define MonitorFromRect mock::Area
#define MonitorFromWindow mock::ScreenFor
#define EnumWindows mock::Windows
#define GetWindowThreadProcessId mock::Identity
#define IsWindowVisible mock::Visible
#define IsIconic mock::Iconic
#define IsZoomed mock::Zoomed
#define IsHungAppWindow mock::Hung
#define GetWindow mock::Owner
#define GetTickCount64 mock::Now
#define FindWindowW mock::Native
#define GetWindowRect mock::Bounds
#define GetWindowLongPtrW mock::Style
#define DwmGetWindowAttribute mock::Attribute
#define SetWindowPos mock::Position
#include "../Services/BarSpace.cpp"

namespace mock {
using lume::BarSpace;
bool Apply(BarSpace& bars,bool top,bool dock,bool side,bool hidden,bool right=false){
    const BarSpace::SideRequest rail{monitor,186,nullptr,right};
    return bars.Apply(reinterpret_cast<HWND>(UINT_PTR{2}),WM_APP+123,96,hidden,
        std::span<const BarSpace::SideRequest>(&rail,side?1:0),top,dock);
}
void VerifyWork(bool top,bool dock,bool side,bool hidden,bool right) {
    RECT expected=baseline;
    if(top)expected.top+=28;
    if(dock)expected.bottom-=hidden?20:68;
    if(side){if(right)expected.right-=186;else expected.left+=186;}
    Check(Work(),expected,"unexpected workspace");
}
void Settle(BarSpace& bars){
    auto ready=bars.Settle();
    if(!ready) {
        Require(!bars.Failed(),"failed before confirmation");
        Require(!bars.Settle(),"accepted unconfirmed resize");
        Flush();
        Require(bars.Settle(),"did not confirm resize");
    }
    Check(apps[0].Visible(),Work(),"maximized border");
    Check(apps[1].Visible(),Work(),"custom border");
    for(size_t i=2;i<apps.size();++i)Require(!apps[i].moves,"changed unrelated window");
}
void DelayedReset() {
    // 旧进程退出后，资源管理器可能在新版本已经收到占位成功应答后才重算工作区。
    for(bool right:{false,true}) for(bool guarded:{false,true}) for(bool second:{false,true}) {
        Reset();
        BarSpace bars;
        const auto target=second?secondary:monitor;
        const BarSpace::SideRequest rail{target,186,guarded?anchor:nullptr,right};
        Require(bars.Apply(reinterpret_cast<HWND>(UINT_PTR{2}),WM_APP+123,96,guarded,
                           {&rail,1},true,true),"initial reservation");
        Settle(bars);
        const auto expected=Work(nullptr,target);
        Require(bars.SideReady(target),"side not confirmed");
        Require((right?expected.right:expected.left)==
                (second?(right?other.right-279:other.left+279):(right?baseline.right-186:baseline.left+186)),
                "wrong scaled reservation");
        if(guarded) inset={};
        else for(auto& [h,s]:slots) if(s.edge==ABE_LEFT || s.edge==ABE_RIGHT) s={};
        Require(!Same(Work(nullptr,target),expected),"mock did not lose reservation");
        Require(!bars.SideReady(target),"cached response treated as live work area");
        if (!second) {
            apps[1].rect=apps[0].rect=Work();
            InflateRect(&apps[0].rect,8,8);
        }
        for(int i=0;i<8 && !bars.Settle();++i) {
            Require(!bars.Failed(),"lost side disabled other bands");
            Flush();
            tick+=80;
        }
        Check(Work(nullptr,target),expected,"lost side not recovered after update");
        Require(bars.SideReady(target),"repaired side not confirmed");
        Settle(bars);
        auto count=edits+insets;
        for(int i=0;i<4;++i) Require(bars.Settle(),"repeated check failed");
        Require(count==edits+insets,"stable side resubmitted");
        bars.Restore();
        Require(!bars.SideReady(target) && bars.Settle(),"late retry survived shutdown");
        Check(Work(nullptr,target),second?other:baseline,"side leaked after recovery");
    }
}
void RejectedSide() {
    for(bool denied:{false,true}) for(bool afterStart:{false,true}) {
        Reset();
        BarSpace bars;
        const BarSpace::SideRequest rails[]{{monitor,186,nullptr,false},{secondary,186,nullptr,true}};
        auto apply=[&]{return bars.Apply(reinterpret_cast<HWND>(UINT_PTR{2}),WM_APP+123,96,false,
                                          rails,true,true);};
        if (!afterStart) refused=ABE_LEFT;
        Require(apply(),"side rejection disabled bands");
        if (afterStart) {
            Settle(bars);
            refused=ABE_LEFT;
            std::erase_if(slots,[](const auto& entry){return entry.second.edge==ABE_LEFT;});
        }
        const auto top=bars.Top(),bottom=bars.Bottom();
        Require(!bars.SideReady(monitor) && bars.SideReady(secondary),"failed screen affected other screen");
        Require(!bars.Settle() && !bars.Failed(),"no independent side retry");
        const auto attempts=denials;
        for(int i=0;i<5;++i) Require(!bars.Settle() && denials==attempts,"busy retry");
        // 每次撤销或重建占位都可能再次收到工作区通知，不可重置等待期和重试次数。
        auto notify=[&] {return bars.Apply(reinterpret_cast<HWND>(UINT_PTR{2}),WM_APP+123,96,false,
                                            rails,true,true,BarSpace::Update::Notification);};
        Require(notify() && notify() && denials==attempts,"work area notification restarted retry");
        if (!denied) refused=98;
        for (int i=0;i<10;++i) {
            tick+=80;
            if (bars.Settle()) break;
            Require(!bars.Failed(),"side retry disabled bands");
            Flush();
        }
        Require(bars.Settle() && !bars.Failed(),"missing stable degraded state");
        Require(bars.SideReady(monitor)!=denied && bars.SideReady(secondary),"incorrect active side");
        Check(bars.Top(),top,"top changed during side repair");
        Check(bars.Bottom(),bottom,"bottom changed during side repair");
        VerifyWork(true,true,!denied,false,false);
        const auto completed=denials;
        tick+=1000;
        Require(bars.Settle() && denials==completed && denials<=3,"permanent rejection kept retrying");
        Require(notify() && bars.Settle() && denials==completed,"work area notification revived failed side");
        Require(bars.SideUnavailable(monitor)==denied && !bars.SideUnavailable(secondary),"unavailable monitor mismatch");
        if(denied) {
            refused=98;
            Require(apply() && bars.SideReady(monitor),"retry required toggling off first");
            Settle(bars);
        }
    }
    // 用户在等待重试时关闭预留。到期确认不允许重新添加已取消的边。
    Reset();
    BarSpace bars;
    refused=ABE_LEFT;
    Require(Apply(bars,false,false,true,false) && !bars.Settle(),"cancel setup");
    refused=98;
    Require(Apply(bars,false,false,false,false),"cancel failed");
    tick+=500;
    Require(bars.Settle() && !bars.SideReady(monitor) && slots.empty(),"canceled side reappeared");
    Check(Work(),baseline,"work area changed after cancellation");
}
void StartupSideRecovery() {
    for (bool second:{false,true}) for (bool right:{false,true}) {
        Reset();
        BarSpace bars;
        const auto target=second?secondary:monitor;
        const auto healthy=second?monitor:secondary;
        const BarSpace::SideRequest rails[]{{target,186,nullptr,right},{healthy,186,nullptr,!right}};
        auto apply=[&](size_t start) {
            return bars.Apply(reinterpret_cast<HWND>(UINT_PTR{2}),WM_APP+123,96,false,
                              {rails+start,2-start},true,true,BarSpace::Update::Notification);
        };
        auto finish=[&] {
            for (int i=0;i<12;++i) {
                if (bars.Settle()) return;
                Require(!bars.Failed(),"side recovery affected other bars");
                Flush();
                tick+=80;
            }
            Require(false,"side recovery did not settle");
        };
        refused=right?ABE_RIGHT:ABE_LEFT;
        Require(apply(0),"startup side rejection disabled bands");
        finish();
        Require(bars.SideUnavailable(target) && bars.SideReady(healthy),"initial failure not isolated");
        const auto steady=Work(nullptr,healthy);
        const auto initial=edits;
        tick+=1200;
        Require(!bars.SettleStartupSides(),"startup retry skipped failed side");
        const auto attempts=denials;
        Require(apply(0) && !bars.Settle() && denials==attempts,"notification bypassed backoff");
        finish();
        Require(bars.SideUnavailable(target) && edits==initial,"failed retry changed healthy reservations");
        tick+=2400;
        refused=98;
        Require(!bars.SettleStartupSides(),"late restart skipped confirmation");
        finish();
        Require(bars.SideReady(target) && !bars.SideUnavailable(target),"late retry failed");
        Require(edits==initial+1 && bars.SideReady(healthy),"resubmitted healthy bars");
        Check(Work(nullptr,healthy),steady,"moved healthy screen");
        Settle(bars);
        tick+=5400;
        Require(bars.SettleStartupSides() && edits==initial+1,"stable startup recheck made edits");
        refused=right?ABE_RIGHT:ABE_LEFT;
        std::erase_if(slots,[](const auto& entry){return entry.second.edge==refused;});
        finish();
        Require(bars.SideUnavailable(target) && apply(1),"disable failed side");
        refused=98;
        finish();
        Require(bars.SettleStartupSides() && !bars.SideReady(target) && bars.SideReady(healthy),
                "startup recovery re-enabled canceled side");
        bars.Restore();
        Require(bars.SettleStartupSides() && slots.empty(),"startup retry after shutdown");
    }
}
void LateWindowRestore() {
    for(bool right:{false,true}) {
        Reset();
        BarSpace bars;
        Require(Apply(bars,true,true,true,true,right),"late window setup");
        const auto expected=Work();
        apps.reserve(12);
        // 自绘窗口在首轮检查时已就位，系统最大化窗口由新实例调整到位。
        apps[1].rect=expected;
        apps.push_back(App{expected});
        apps.push_back(App{expected});
        apps.push_back(App{expected,{},0,true});
        Settle(bars);
        // 旧实例的还原稍后到达，既可能只改了一侧，也可能连上下栏一起丢失。
        apps[0].rect=expected;
        if (right) apps[0].rect.right=baseline.right;
        else apps[0].rect.left=baseline.left;
        InflateRect(&apps[0].rect,8,8);
        apps[1].rect=baseline;
        apps[3].rect=baseline;  // 起初未贴齐的普通窗口。
        apps[4].iconic=false;   // 用户自行还原。
        apps[5].cloaked=false;  // 其他桌面窗口重新出现。
        apps[6].rect={302,155,1260,840};
        apps[7].rect=baseline;
        ++apps[7].generation;   // 窗口句柄被其他线程复用。
        apps[8].rect=baseline;
        apps[8].zoomed=false;   // 用户取消了最大化。
        apps.push_back(App{baseline}); // 启动后才创建。
        tick+=420;
        Require(!bars.Settle(true) && !bars.Failed(),"late old-process restore was not detected");
        Require(!bars.Settle() && !bars.Failed(),"accepted unconfirmed late window resize");
        Flush();
        Settle(bars);
        Require(apps[0].moves==2 && apps[1].moves==1,"late resize was duplicated");
        apps[1].rect=baseline;
        tick+=1200;
        Require(bars.Settle() && bars.Settle(true) && apps[1].moves==1,"kept correcting windows after startup");
        bars.Restore();
        Flush();
        Check(apps[0].Visible(),baseline,"late correction lost original window size");
        Check(apps[6].rect,{302,155,1260,840},"user resize was not preserved");
    }
}
void ExistingArea() {
    for (bool right:{false,true}) for (bool timeout:{false,true}) {
        Reset();
        BarSpace bars;
        // 新进程首次读取时系统仍在报告旧版本相同的占位，应用已经回到系统工作区。
        handover={right?0L:186L,28,right?1734L:1920L,1012};
        Require(Apply(bars,true,true,true,true,right),"handover setup");
        Settle(bars);
        Require(apps[0].moves==1 && apps[1].moves==1,"inherited work area skipped window fit");
        apps[1].rect=baseline;
        deny=!timeout;
        tick+=420;
        if (timeout) {
            Require(!bars.Settle(true),"slow application did not enter confirmation");
            tick+=700;
        }
        Require(bars.Settle(!timeout) && !bars.Failed(),"late application disabled healthy bars");
        VerifyWork(true,true,true,true,right);
        deny=false;
        // 即使应用到本次确认结束后才处理消息，退出也要抵消队列里的迟到调整。
        bars.Restore();
        Flush();
        Check(apps[0].Visible(),baseline,"handover lost pre-Lume bounds");
        Check(apps[1].Visible(),baseline,"rejected application was resized on exit");
    }
    // 只改变一条侧边时，个别应用拒绝移动，不应拆除已经正常工作的上下栏。
    Reset();
    BarSpace bars;
    Require(Apply(bars,true,true,false,true),"existing bands");
    Settle(bars);
    deny=true;
    Require(Apply(bars,true,true,true,true),"enable side");
    Require(bars.Settle() && !bars.Failed(),"horizontal-only correction disabled bands");
    VerifyWork(true,true,true,true,false);
    deny=false;
}
void All() {
    unsigned scenarios=0;
    for(int bits=0;bits<64;++bits){
        Reset();
        bool menu=bits&1,dock=bits&2,rail=bits&4,hidden=bits&8,right=bits&16;
        includeSelf=bits&32;
        BarSpace bars;
        Require(Apply(bars,menu,dock,rail,hidden,right),"initial apply failed");
        VerifyWork(menu,dock,rail,hidden,right);
        Require(slots.size()==size_t(menu+dock+rail),"disabled band still registered");
        Settle(bars);
        auto first=edits;
        for(int i=0;i<4;++i){
            Require(Apply(bars,menu,dock,rail,hidden,right),"repeat failed");
            Settle(bars);
        }
        Require(first==edits,"repeated work-area registration");
        Require(apps[0].moves==unsigned(menu||dock||rail)&&apps[1].moves==apps[0].moves,"more than one correction");
        Require(Apply(bars,!menu,dock,rail,hidden,right),"menu toggle failed");
        VerifyWork(!menu,dock,rail,hidden,right);
        Settle(bars);
        Require(Apply(bars,!menu,!dock,!rail,hidden,!right),"dock/side toggle failed");
        VerifyWork(!menu,!dock,!rail,hidden,!right);
        Settle(bars);
        bars.Restore();Flush();
        Check(apps[0].Visible(),baseline,"zoomed window not restored");
        Check(apps[1].Visible(),baseline,"custom window not restored");
        ++scenarios;
    }
    for(UINT edge:{ABE_TOP,ABE_BOTTOM}){
        Reset();refused=edge;BarSpace bars;
        Require(!Apply(bars,true,true,true,false),"accepted rejected band");
        VerifyWork(edge!=ABE_TOP,edge!=ABE_BOTTOM,true,false,false);
        Settle(bars);
    }
    {
        Reset();BarSpace bars;stale=true;
        Require(Apply(bars,true,true,false,false),"delayed shell setup failed");
        Require(!bars.Settle()&&!bars.Failed()&&!apps[0].moves,"acted before shell ready");
        tick+=700;Require(!bars.Settle()&&bars.Failed(),"no shell timeout");
    }
    {
        Reset();BarSpace bars;deny=true;
        Require(Apply(bars,true,true,false,false),"rejected app setup failed");
        Require(!bars.Settle()&&bars.Failed(),"accepted rejected window");
    }
    {
        Reset();BarSpace bars;denyElevated=true;
        Require(Apply(bars,true,true,false,false),"elevated app setup failed");
        Require(bars.Settle()&&!bars.Failed(),"elevated UIPI window tore down bars");
        bars.Restore();
    }
    {
        Reset();BarSpace bars;
        Require(Apply(bars,true,true,false,false),"override setup failed");
        Settle(bars);
        const RECT changed{20,100,1300,870};
        apps[1].rect=changed;
        bars.Restore();Flush();
        Check(apps[1].rect,changed,"overrode user");
    }
    {
        Reset();BarSpace bars;
        Require(Apply(bars,true,true,false,false),"late exit setup failed");
        Require(!bars.Settle(),"premature confirmation");
        bars.Restore();Flush();
        Check(apps[0].Visible(),baseline,"pending zoomed exit");
        Check(apps[1].Visible(),baseline,"pending custom exit");
    }
    DelayedReset();
    RejectedSide();
    StartupSideRecovery();
    LateWindowRestore();
    ExistingArea();
    std::printf("已验证 %u 种工作区组合、升级后主副屏侧边恢复、独立重试与取消、拒绝或延时响应和退出恢复。\n",scenarios);
}
}
int main() {
    try {mock::All();}
    catch(const std::exception& e) {std::fprintf(stderr,"%s\n",e.what());return 1;}
}
