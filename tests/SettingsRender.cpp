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
          int scroll=0,UpdateStatus update={},bool keyboard=false,std::optional<bool> autoStart=true,bool autoStartError=false,
          SettingsAgent::Feedback feedback=SettingsAgent::Feedback::Idle) {
    SettingsView v;
    v.page=page;
    v.dark=dark;
    v.update=std::move(update);
    v.autoStart=autoStart;
    v.autoStartError=autoStartError;
    if (page==SettingsView::Page::Agent) {
        // 图片只用示例路径，避免把本机目录带进演示图。
        v.agent.command=SettingsAgent::HelpCommand(LR"(D:\我的应用\微光桌面\Lume 便携版.exe)");
        v.agent.feedback=feedback;
    }
    v.Arrange(m,w,h,dpi);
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
bool agents(const std::filesystem::path& out,const Model& m) {
    using Page=SettingsView::Page;
    using enum SettingsAgent::Feedback;
    constexpr int copy=SettingsView::navCount;
    constexpr auto path=LR"(D:\工作 台\O'Neil\微光 & $x ’ 便携版.exe)";
    constexpr auto command=LR"(& 'D:\工作 台\O''Neil\微光 & $x ’’ 便携版.exe' --agent-help | Out-String)";
    if (SettingsAgent::ProgramPath().empty() || SettingsAgent::HelpCommand(path)!=command ||
        !SettingsAgent::HelpCommand(L"").empty() || !SettingsAgent::HelpCommand(L"异常\n换行").empty()) return false;
    SettingsView view;
    view.Navigate(Page::Agent);
    view.Arrange(m,480,370);
    // 模拟写入，不打开系统剪贴板。路径无效时禁用按钮，且不调用写入函数。
    static std::wstring captured;
    captured=L"原内容";
    view.agent.writer=[](HWND,const std::wstring& text){captured=text;return true;};
    if (view.rows.size()!=copy+1 || view.rows[copy].enabled || view.agent.Copy(nullptr)!=Failed ||
        captured!=L"原内容") return false;
    view.agent.command=SettingsAgent::HelpCommand(path);
    if (view.agent.Copy(nullptr)!=Copied || captured!=view.agent.Prompt() ||
        captured!=std::wstring(SettingsAgent::before)+L"\r\n"+command+L"\r\n"+SettingsAgent::after) return false;
    view.agent.writer=[](HWND,const std::wstring&){return false;};
    if (view.agent.Copy(nullptr)!=Failed) return false;
    view.agent.feedback=Failed;
    view.Navigate(Page::Dock);
    if (view.agent.feedback!=Idle) return false;

    // 便携版长路径的软换行不丢字符、不拆代理项，滚动到页尾仍能用键盘回到复制按钮。
    std::wstring longPath=L"D:\\";
    for (int i=0;i<16;++i) longPath+=L"工作区"+std::wstring(18,L'中')+L" \U0001F4C1 背景资料\\";
    view.agent.command=SettingsAgent::HelpCommand(longPath+L"微光桌面.exe");
    for (int dpi:{96,120,144,192}) for (int w:{480,610,824}) for (int h:{370,610}) {
        view.Navigate(Page::Agent);
        view.Arrange(m,w,h,dpi);
        if (!view.rows[int(Page::Agent)].checked || view.rows[copy].option!=SettingsView::Option::CopyAgentPrompt ||
            view.rows[copy-2].area.bottom()>view.rows[copy-1].area.y || view.groups.size()!=2 ||
            view.groups[0].area.bottom()>=view.groups[1].area.y) return false;
        std::wstring joined;
        for (const auto& part:view.agentLines) {
            if (part.empty() || IS_LOW_SURROGATE(part.front()) || IS_HIGH_SURROGATE(part.back())) return false;
            joined+=part;
        }
        if (joined!=view.agent.command || !view.Scroll(view.limit) ||
            !view.Focus(copy) || view.focus!=copy || !view.keyboard) return false;
        const auto box=view.rows[copy].area;
        if (view.Hit({box.x+box.w/2,box.y+box.h/2-view.scroll})!=copy) return false;
    }
    return save(out/L"agent.png",m,Page::Agent,824,610,96,false) &&
           save(out/L"agent-night.png",m,Page::Agent,824,610,144,true,0,{},true,true,false,Copied) &&
           save(out/L"agent-compact.png",m,Page::Agent,480,370,120,false,0,{},true,true,false,Failed) &&
           save(out/L"agent-compact-scroll.png",m,Page::Agent,480,370,192,true,999);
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
    u.version=L"0.19.1";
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

bool draw(const std::filesystem::path& out,bool agentOnly) {
    std::filesystem::create_directories(out);
    Model m;
    if (agentOnly) return agents(out,m);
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
           agents(out,m) && updates(out,m) &&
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
    const bool agentOnly=argc==3 && std::wstring_view(argv[2])==L"--agent-only";
    if (argc!=2 && !agentOnly) return 2;
    const auto ole=OleInitialize(nullptr);
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token,&input,nullptr)!=Gdiplus::Ok) return 3;
    const bool ok=draw(argv[1],agentOnly);
    Gdiplus::GdiplusShutdown(token);
    if (SUCCEEDED(ole)) OleUninitialize();
    return ok?0:1;
}
