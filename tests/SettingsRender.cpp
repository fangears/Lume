// 复用产品实际绘制函数，离屏输出不同缩放、尺寸与配色的设置页。
#include "src/SettingsView.h"
#include "src/TaskMenu.h"
#include <algorithm>
#include <objidl.h>
#include <gdiplus.h>
#include <filesystem>
#include <cstdio>

namespace {
using namespace lume;
constexpr CLSID png={0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0x00,0x00,0xf8,0x1e,0xf3,0x2e}};
bool save(std::filesystem::path path,const Model& m,SettingsView::Page page,int w,int h,int dpi,bool dark,
          int scroll=0,UpdateStatus update={},bool keyboard=false,std::optional<bool> autoStart=true,bool autoStartError=false) {
    SettingsView v;
    v.page=page;
    v.dark=dark;
    v.update=std::move(update);
    v.autoStart=autoStart;
    v.autoStartError=autoStartError;
    v.Arrange(m,w,h);
    if (keyboard) v.Focus(SettingsView::navCount);
    v.Scroll(scroll);
    FontCache fonts;
    DockPalette palette;
    HDC dc=CreateCompatibleDC(nullptr);
    BITMAPINFO bi{};
    bi.bmiHeader={sizeof(BITMAPINFOHEADER),MulDiv(w,dpi,96),-MulDiv(h,dpi,96),1,32,BI_RGB};
    void* pixels{};
    auto bitmap=CreateDIBSection(dc,&bi,DIB_RGB_COLORS,&pixels,nullptr,0);
    if (!bitmap) {DeleteDC(dc);return false;}
    auto previous=SelectObject(dc,bitmap);
    v.Draw(dc,dpi,m,LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1)),fonts,palette);
    GdiFlush();
    bool ok;
    {
        const auto width=bi.bmiHeader.biWidth;
        Gdiplus::Bitmap image(width,-bi.bmiHeader.biHeight,width*4,PixelFormat32bppRGB,static_cast<BYTE*>(pixels));
        ok=image.Save(path.c_str(),&png)==Gdiplus::Ok;
    }
    SelectObject(dc,previous);
    DeleteObject(bitmap);
    DeleteDC(dc);
    return ok;
}
bool updates(const std::filesystem::path& out,const Model& m) {
    using enum UpdatePhase;
    using Page=SettingsView::Page;
    UpdateStatus u;
    auto sample=[&](const wchar_t* file,UpdatePhase phase,int w=824,int h=610,int dpi=96,bool dark=false,
                    bool keyboard=false,int scroll=0) {
        u.phase=phase;
        return save(out/file,m,Page::Updates,w,h,dpi,dark,scroll,u,keyboard);
    };
    if (!sample(L"updates-idle.png",Idle) ||
        !save(out/L"startup-unavailable.png",m,Page::Updates,480,370,120,true,999,u,false,std::nullopt) ||
        !save(out/L"startup-denied.png",m,Page::Updates,610,540,144,false,0,u,false,false,true) ||
        !sample(L"updates-checking.png",Checking,480,370,120)) return false;
    u.checked=L"今天  10:36";
    u.installed=true;
    if (!sample(L"updates-current.png",Current)) return false;
    u.version=L"0.15.1";
    u.progress=64;
    if (!sample(L"updates.png",Available) || !sample(L"updates-night.png",Available,824,610,192,true) ||
        !sample(L"updates-compact.png",Available,480,370,120,false,true) ||
        !save(out/L"updates-dot.png",m,Page::Dock,824,610,96,false,0,u) ||
        !sample(L"updates-download.png",Downloading) || !sample(L"updates-small.png",Downloading,480,370,144,true) ||
        !sample(L"updates-applying.png",Applying)) return false;
    u.detail=L"点“立即重启”完成更新，退出微光将取消本次更新。";
    if (!sample(L"updates-ready.png",Ready,610,540,144,true) ||
        !save(out/L"updates-dot-small.png",m,Page::Zones,480,370,120,true,0,u)) return false;
    u.version.clear();
    u.automatic=false;
    u.detail=L"暂时无法连接到更新服务。请检查网络连接，或稍后再试。";
    return sample(L"updates-failed.png",Failed) && sample(L"updates-error.png",Failed,480,370,120,true,true) &&
           sample(L"updates-error-scroll.png",Failed,480,370,120,true,false,999);
}
bool taskMenu(const std::filesystem::path& path,int dpi,bool dark) {
    Model model;
    WindowItem app;
    app.appName=L"Google Chrome";
    app.handle=reinterpret_cast<HWND>(UINT_PTR{1});
    app.processId=1;
    app.title=L"工作台 - Google Chrome";
    app.exePath=L"C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe";
    app.isActive=true;
    auto window=app;
    window.isActive=false;
    window.handle=reinterpret_cast<HWND>(UINT_PTR{2});
    window.title=L"项目排期与活动准备资料（示例网页） - Google Chrome";
    model.systemHidden=true;
    if (!model.AddPin(DockTarget::From(app))) return false;
    model.SetWindows({app,window});
    const auto layout=model.Dock();
    auto b=std::ranges::find(layout.buttons,0,&Button::dockSlot);
    if (b==layout.buttons.end()) return false;
    const auto rows=menu::TaskRows(model,*b,app);
    std::vector<const menu::Entry*> commands{nullptr};
    for (const auto& e:rows) commands.push_back(&e);
    FontCache fonts;
    HICON icon{};
    PrivateExtractIconsW(app.exePath.c_str(),0,MulDiv(17,dpi,96),MulDiv(17,dpi,96),&icon,nullptr,1,0);
    menu::TaskStyle style{dpi,dark,icon?icon:LoadIconW(nullptr,IDI_APPLICATION),fonts,commands};
    int h=0,w=0;
    std::vector<RECT> bounds;
    for (UINT i=1;i<commands.size();++i) {
        MEASUREITEMSTRUCT size{ODT_MENU,0,i};
        if (!style.Measure(size)) return false;
        w=size.itemWidth;
        bounds.push_back({0,h,w,h+int(size.itemHeight)});
        h+=size.itemHeight;
    }
    const auto dc=CreateCompatibleDC(nullptr);
    BITMAPINFO info{};
    info.bmiHeader={sizeof(BITMAPINFOHEADER),w,-h,1,32,BI_RGB};
    void* pixels{};
    auto bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
    if (!bitmap) {DeleteDC(dc);if (icon) DestroyIcon(icon);return false;}
    auto original=SelectObject(dc,bitmap);
    for (UINT i=1;i<commands.size();++i) {
        DRAWITEMSTRUCT item{ODT_MENU,0,i,ODA_DRAWENTIRE,i==3?UINT(ODS_SELECTED):0,nullptr,dc,bounds[i-1]};
        style.Draw(item);
    }
    GdiFlush();
    bool ok{};
    {
        Gdiplus::Bitmap image(w,h,w*4,PixelFormat32bppRGB,static_cast<BYTE*>(pixels));
        ok=image.Save(path.c_str(),&png)==Gdiplus::Ok;
    }
    SelectObject(dc,original);
    DeleteObject(bitmap);
    DeleteDC(dc);
    if (icon) DestroyIcon(icon);
    return ok;
}

bool draw(const std::filesystem::path& out) {
    std::filesystem::create_directories(out);
    Model m;
    m.shortcut=m.stageMode=true;
    m.stageDisplays={{nullptr,42,L"主屏  ·  2560 × 1080",{0,0,2560,1080}},
                     {nullptr,43,L"屏幕 2  ·  1920 × 3072",{2560,0,4480,3072}}};
    if (m.ReserveStage(1)) m.ToggleReserve(1);
    using Page=SettingsView::Page;
    auto zone=[&](const wchar_t* file,ZoneStyle style,int w,int h,int dpi,bool dark,int scroll=0) {
        m.zoneStyle=style;
        return save(out/file,m,Page::Zones,w,h,dpi,dark,scroll);
    };
    m.reservations={ReservationState::Unavailable};
    if (!save(out/L"stage-retry.png",m,Page::Stage,824,610,96,false) ||
        !save(out/L"stage-retry-night.png",m,Page::Stage,480,370,120,true,999)) return false;
    m.reservations.clear();
    m.missionKeys[0]={MOD_CONTROL|MOD_ALT|MOD_SHIFT,VK_MULTIPLY};
    m.missionKeys[1]={};
    if (!save(out/L"mission-long.png",m,Page::Mission,480,370,120,false)) return false;
    m.missionKeys=defaultMissionKeys;
    m.dockStyle=DockStyle::Transparent;
    m.dockZoom=200;
    if (!save(out/L"dock-clear.png",m,Page::Dock,824,610,120,false) ||
        !save(out/L"dock-scrolled.png",m,Page::Dock,480,370,120,false,999)) return false;
    m.dockStyle=DockStyle::Opaque;
    m.dockZoom=125;
    if (!save(out/L"dock-solid.png",m,Page::Dock,610,590,144,true)) return false;
    m.dockStyle=DockStyle::Frosted;
    m.dockZoom=defaultDockZoom;
    m.dockMagnify=false;
    if (!save(out/L"dock-off.png",m,Page::Dock,824,610,96,false)) return false;
    m.dockMagnify=true;
    return taskMenu(out/L"task-menu.png",96,false) && taskMenu(out/L"task-menu-night.png",144,true) &&
           updates(out,m) &&
           save(out/L"dock.png",m,Page::Dock,824,610,96,false) &&
           save(out/L"stage.png",m,Page::Stage,824,610,96,false) &&
           save(out/L"mission.png",m,Page::Mission,824,610,96,false) &&
           save(out/L"mission-small.png",m,Page::Mission,480,370,120,true) &&
           save(out/L"mission-medium.png",m,Page::Mission,610,540,144,false) &&
           save(out/L"zones.png",m,Page::Zones,824,610,96,false) &&
           zone(L"zones-light.png",ZoneStyle::Light,824,610,96,false) &&
           zone(L"zones-dark.png",ZoneStyle::Dark,824,610,96,false) &&
           zone(L"zones-compact.png",ZoneStyle::Frosted,480,370,120,false) &&
           zone(L"zones-scrolled.png",ZoneStyle::Light,480,370,120,false,999) &&
           zone(L"zones-narrow.png",ZoneStyle::Dark,610,540,144,true) &&
           zone(L"zones-night.png",ZoneStyle::Frosted,824,610,192,true) &&
           save(out/L"dark.png",m,Page::Stage,824,610,192,true) &&
           save(out/L"compact.png",m,Page::Dock,480,370,120,false) &&
           save(out/L"narrow.png",m,Page::Stage,614,496,144,true,100) &&
           m.SetStagePosition(1,StageSide::Right) && save(out/L"right.png",m,Page::Stage,824,610,96,false) &&
           save(out/L"small.png",m,Page::Stage,480,370,120,false,200);
}
}
int wmain(int argc,wchar_t** argv) {
    if (argc!=2) return 2;
    const auto ole=OleInitialize(nullptr);
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token,&input,nullptr)!=Gdiplus::Ok) return 3;
    const bool ok=draw(argv[1]);
    Gdiplus::GdiplusShutdown(token);
    if (SUCCEEDED(ole)) OleUninitialize();
    return ok?0:1;
}
