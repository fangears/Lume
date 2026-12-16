// 复用产品实际绘制函数，离屏输出不同缩放、尺寸与配色的设置页。
#include "src/SettingsView.h"
#include <objidl.h>
#include <gdiplus.h>
#include <filesystem>
#include <cstdio>

namespace {
using namespace lume;
constexpr CLSID png={0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0x00,0x00,0xf8,0x1e,0xf3,0x2e}};
bool save(std::filesystem::path path,const Model& m,SettingsView::Page page,int w,int h,int dpi,bool dark,
          int scroll=0,UpdateStatus update={},bool keyboard=false) {
    SettingsView v;
    v.page=page;
    v.dark=dark;
    v.update=std::move(update);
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
    v.Draw(dc,dpi,m,LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1)),fonts,palette,true);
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
    if (!sample(L"updates-idle.png",Idle) || !sample(L"updates-checking.png",Checking,480,370,120)) return false;
    u.checked=L"今天  10:36";
    u.installed=true;
    if (!sample(L"updates-current.png",Current)) return false;
    u.version=L"0.13.0";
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
    return updates(out,m) &&
           save(out/L"dock.png",m,Page::Dock,824,610,96,false) &&
           save(out/L"stage.png",m,Page::Stage,824,610,96,false) &&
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
