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
RECT screen{0,0,1920,1080};
RECT baseline{0,0,1920,1032};
ULONGLONG tick=200;
UINT refused=98;
bool stale=false,includeSelf=false,deny=false;
unsigned edits=0;
struct App {
    RECT rect{},next{};
    LONG border{};
    bool zoomed{},iconic{},cloaked{};
    unsigned moves{};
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
    auto outer=baseline;
    InflateRect(&outer,8,8);
    RECT ordinary=baseline;
    ordinary.right-=100;
    apps={App{outer,{},8,true},App{baseline},App{screen},App{ordinary},App{baseline,{},0,true,true},App{baseline,{},0,true,false,true}};
    stale=includeSelf=deny=false;
    refused=98;
    edits=0;
}
RECT Work(HWND except=nullptr) {
    auto r=baseline;
    for(auto [h,s]:slots) {
        if(h==except) continue;
        if(s.edge==ABE_LEFT) r.left=s.rect.right;
        if(s.edge==ABE_RIGHT) r.right=s.rect.left;
        if(s.edge==ABE_TOP) r.top=s.rect.bottom;
        if(s.edge==ABE_BOTTOM) r.bottom=s.rect.top;
    }
    return r;
}
UINT_PTR Bar(UINT msg,PAPPBARDATA data) {
    const auto window=data->hWnd;
    switch(msg) {
        case ABM_GETTASKBARPOS: data->uEdge=ABE_BOTTOM;data->rc={0,1032,1920,1080};return 1;
        case ABM_NEW:return slots.try_emplace(window).second;
        case ABM_QUERYPOS: data->rc=Work(includeSelf?nullptr:window);return 1;
        case ABM_SETPOS:
            if(data->uEdge==refused) return 0;
            slots.at(window)={data->uEdge,data->rc};
            ++edits;
            return 1;
        case ABM_WINDOWPOSCHANGED:return 1;
        case ABM_REMOVE:return slots.erase(window);
    }
    return 0;
}
BOOL Info(HMONITOR s,MONITORINFO* info){
    if(s!=monitor)return FALSE;
    info->rcWork=stale?baseline:Work();info->rcMonitor=screen;info->dwFlags=MONITORINFOF_PRIMARY;
    return TRUE;
}
HMONITOR Point(POINT,DWORD){return monitor;}
HMONITOR Area(const RECT*,DWORD){return monitor;}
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
DWORD Identity(HWND h,DWORD* pid){Get(h); *pid=GetCurrentProcessId()+1;return 2024;}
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
    Require((flags&(SWP_NOACTIVATE|SWP_ASYNCWINDOWPOS))==(SWP_NOACTIVATE|SWP_ASYNCWINDOWPOS),"changed activation or synchronous");
    a->next={x,y,x+w,y+height};++a->moves;return TRUE;
}
void Flush(){for(auto& a:apps)if(!IsRectEmpty(&a.next)){a.rect=a.next;a.next={};}}
}
namespace lume {
bool ShellVisibility::Inset(HWND,HMONITOR,LONG,bool){throw std::runtime_error("unexpected shell inset");}
}
#define SHAppBarMessage mock::Bar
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
    std::printf("已验证 %u 种工作区组合、重复申请、拒绝或延时响应和退出恢复。\n",scenarios);
}
}
int main() {
    try {mock::All();}
    catch(const std::exception& e) {std::fprintf(stderr,"%s\n",e.what());return 1;}
}
