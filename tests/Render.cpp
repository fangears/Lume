// 离屏绘制样例。仅显式指定 6 时使用系统托盘原图标，不截屏、不保存标题、不操作应用。
#include "src/Paint.h"
#include "src/TopPanels.h"
#include "src/DockGlass.h"
#include "src/StageView.h"
#include "src/ZoneSnap.h"
#include "SampleScene.h"
#include "PreviewSample.h"
#include <objidl.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <shlobj.h>
#include <algorithm>
#include <memory>
#include <filesystem>
#include <cstdio>
using namespace lume;
namespace {
using Icon=std::shared_ptr<HICON__>;
Icon stock(SHSTOCKICONID type) {
    SHSTOCKICONINFO info{sizeof(info)};
    SHGetStockIconInfo(type,SHGSI_ICON|SHGSI_LARGEICON,&info);
    return Icon(info.hIcon,DestroyIcon);
}
Icon local(const wchar_t* path) {
    HICON image{};
    if (PrivateExtractIconsW(path,0,64,64,&image,nullptr,1,0)==1 && image)
        return Icon(image,DestroyIcon);
    return stock(SIID_APPLICATION);
}
std::vector<TrayItem> currentIcons() {
    std::vector<TrayItem> items;
    auto target=CreateWindowW(L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,nullptr,nullptr);
    if (!target) return {};
    TrayService tray;
    constexpr UINT done=WM_APP+91;
    if (tray.Start(target,done)) {
        const auto end=GetTickCount64()+3000;
        MSG msg{};
        while (GetTickCount64()<end) {
            if (PeekMessageW(&msg,target,done,done,PM_REMOVE)) {
                items=tray.Snapshot();
                break;
            }
            MsgWaitForMultipleObjectsEx(0,nullptr,80,QS_POSTMESSAGE,0);
        }
        tray.Stop();
    }
    DestroyWindow(target);
    return items;
}
int render(int dpi,bool narrow,int panel,const std::filesystem::path& output) {
    const bool control=panel==1;
    const bool previewPanel=panel==13 || panel==14;
    const bool status=panel>=15 && panel<=19,overview=panel==18,pages=panel==20;
    constexpr BatteryState power[]={{74},{48,true,true},{100,true},{62,false,false,true},{8}};
    const bool batteries=panel==11,barOnly=batteries || panel==6;
    Model m;
    // 7、8、9 与默认预览使用相同布局，分别验证普通浅色、普通深色及深色毛玻璃。
    if (panel==7 || panel==8) m.zoneStyle=panel==7?ZoneStyle::Light:ZoneStyle::Dark;
    m.width=narrow?900:1440;
    m.height=narrow?624:804;
    m.dockBottom=m.height+68;
    m.desktopName=L"桌面 1 / 2";
    m.desktopReady=m.shortcut=m.systemHidden=true;
    m.overlay=panel==0 || (panel>=7 && panel<=10);
    auto logo=local(L"src\\Lume.ico");
    auto folder=stock(SIID_FOLDER);
    auto note=stock(SIID_DOCASSOC);
    auto photos=stock(SIID_IMAGEFILES);
    auto player=stock(SIID_MEDIACDAUDIO);
    Icon chart(sample::AppIcon(0),DestroyIcon),notes(sample::AppIcon(1),DestroyIcon),picture(sample::AppIcon(2),DestroyIcon);
    auto add=[&](std::wstring name,int type,Icon icon) {
        m.files.push_back({name,name,std::wstring(categories[type]),icon});
    };
    for (auto s:{L"项目资料",L"设计稿",L"活动照片",L"旅行计划",L"归档",L"图片整理",L"会议记录"})
        add(s,1,folder);
    for (auto s:{L"设计说明.md",L"待办事项.txt",L"周报.docx",L"参考清单.csv"})
        add(s,3,note);
    for (auto s:{L"海边.jpg",L"雪山.jpg",L"湖畔.jpg"}) add(s,4,photos);
    m.zones.at(4).folded=true;
    m.autoZones=true;
    m.Classify();
    if (!m.overlay && !narrow && panel!=12) {
        m.zones.at(1).placement={350,80,472,228};
        m.zones.at(3).placement={350,322,472,146};
        m.zones.at(4).placement={350,482,472,146};
    }
    if (control) m.zones.at(4).Browse(-1);
    auto main=reinterpret_cast<HMONITOR>(UINT_PTR{1});
    auto side=reinterpret_cast<HMONITOR>(UINT_PTR{2});
    m.displays={main,side};
    std::vector<WindowItem> apps;
    auto app=[&](const wchar_t* name,Icon icon,HMONITOR screen) {
        auto n=apps.size()+1;
        apps.push_back({reinterpret_cast<HWND>(n),static_cast<DWORD>(n),name,name,
                        std::wstring(L"C:\\Demo\\")+name+L".exe",icon.get(),false,false,screen});
    };
    app(L"概览",chart,main);
    app(L"备忘录",notes,main);
    app(L"照片",picture,main);
    app(L"音乐",player,side);
    if (previewPanel) {
        m.width=narrow?824:1080;
        m.height=286;
        m.dockBottom=m.height+68;
        apps.pop_back();
        app(L"概览",chart,main);
        apps[3].isActive=true;
        apps[0].isMinimized=apps[1].isMinimized=true;
        apps[0].previewSize={1600,960};
        apps[1].previewSize={1024,768};
        m.battery={73};
        m.status={Connection::Wireless,4,Bluetooth::On,52,false};
    }
    if (panel==12) {
        // 同一应用的六扇窗口。两组左右分屏各占一张，另两扇独立显示。
        m.stageMode=m.showZones=true;
        apps.clear();
        for (int i=0;i<6;++i) {
            app(L"概览",chart,main);
            auto& item=apps.back();
            item.processId=42;
            item.stageParked=item.isMinimized=true;
            if (i>=4) continue;
            item.snapGroup=1+i/2;
            const int mid=i<2?960:1280;
            item.snapBounds={i%2?mid:0,0,i%2?1920:mid,1080};
        }
    }
    if (panel==4 || panel==1 || panel==5 || batteries) {
        apps[0].isActive=true;
        // 示例项目使用自己的绘制资源，实际程序只展示系统报告的后台应用。
        for (auto& icon:{chart,notes,picture}) {
            TrayItem item{};
            item.icon=icon.get();
            item.canInvoke=true;
            m.trayItems.push_back(std::move(item));
        }
    }
    if (status) {
        m.showMenuBar=false;
        m.barHeight=0;
        m.width=overview?1120:panel==19?(narrow?380:608):narrow?824:1080;
        m.height=overview?436:panel==19?132:62;
        m.dockBottom=m.height+68;
        m.dockStyle=panel==16?DockStyle::Opaque:panel==17?DockStyle::Transparent:DockStyle::Frosted;
        m.battery={76,true,true};
        m.status={Connection::Wireless,4,Bluetooth::On,62,false};
        if (panel==16) {
            m.status={Connection::Offline,-1,Bluetooth::Off,18,true};
            m.battery={18};
        }
        if (overview) {
            apps.clear();
            for (int i=0;i<3;++i) {
                app(L"概览",chart,main);
                app(L"备忘录",notes,main);
                app(L"照片",picture,main);
            }
            for (auto& window:apps) window.isMinimized=window.stageParked=true;
        }
        if (panel==19) for (auto icon:{chart,notes,picture,player}) {
            TrayItem item{};
            item.icon=icon.get();
            m.trayItems.push_back(std::move(item));
        }
    }
    if (pages) {
        m.showDock=m.showMenuBar=false;
        m.barHeight=0;
        m.width=636;
        m.height=448;
        apps.clear();
        for (int i=0;i<7;++i) {
            if (i%3==0) app(L"概览",chart,main);
            else if (i%3==1) app(L"备忘录",notes,main);
            else app(L"照片",picture,main);
            apps.back().stageParked=apps.back().isMinimized=true;
        }
    }
    m.SetWindows(std::move(apps));
    if (panel==12 && m.Rail(true,main,m.height).count!=4) return 8;
    m.MoveDockItem(0,{0,true});
    m.stageMode=true;
    m.stageDisplays={{main,1,L"主屏"},{side,2,L"屏幕 2"}};
    if (panel==10) {
        // 使用真实拖动算法，从右侧仅剩 6 像素、顶边差 5 像素的位置吸附。
        const int id=m.AddZone(L"设计项目");
        for (auto name:{L"项目资料",L"设计稿",L"设计说明.md",L"待办事项.txt"})
            m.Assign(name,id);
        m.SetZoneOrder(id,ZoneOrder::For(ZoneSort::Type));
        const Box start=m.zones.at(id).placement={50,426,narrow?320:472,146};
        const auto layouts=m.Zones(true);
        const auto first=std::ranges::find(layouts,1,&Layout::zone)->bounds;
        ZoneSnap move(m,*std::ranges::find(layouts,id,&Layout::zone),false);
        for (const auto& layout:layouts) move.Include(layout);
        const auto landed=move.Preview(first.x-6-start.right(),first.y+5-start.y);
        if (!move.Finish(m,false) || landed.right()+zoneGap!=first.x || landed.y!=first.y) return 5;
        // 管理工具栏下方的首行仅是临时位置。检查显示、持久化和收起工具栏后的三个坐标。
        const auto shown=m.Zones(true);
        const auto visible=std::ranges::find(shown,id,&Layout::zone);
        if (visible==shown.end() || visible->bounds!=landed) return 6;
        auto expected=landed;
        expected.y=ZoneTopInset(m.width);
        m.overlay=false;
        const auto normal=m.Zones(true);
        const auto restored=std::ranges::find(normal,id,&Layout::zone);
        if (m.zones.at(id).placement!=expected || restored==normal.end() || restored->bounds!=expected) return 7;
        m.overlay=true;
    }
    if (panel==6) {
        m.trayItems=currentIcons();
        if (m.trayItems.empty()) return 77;
        m.battery=BatteryState::Read();
        m.width=narrow?283:621;
    }
    if (batteries) m.width=narrow?214:520;
    const int top=MulDiv(m.barHeight,dpi,96);
    int w=MulDiv(m.width,dpi,96),h=MulDiv(barOnly?28:m.height+(m.showDock?68:0)+m.barHeight,dpi,96);
    if (batteries) h*=static_cast<int>(std::size(power));
    BITMAPINFO info{};
    info.bmiHeader={sizeof(BITMAPINFOHEADER),w,-h,1,32,BI_RGB};
    void* bits{};
    HDC dc=CreateCompatibleDC(nullptr);
    HBITMAP image=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    if (!dc || !image || !bits) return 1;
    auto old=SelectObject(dc,image);
    FontCache fonts;
    sample::Background(dc,w,h);
    GdiFlush();
    DockGlass glass;
    StageView stage;
    DockPalette palette;
    palette.dark=panel==9 || panel==14 || panel==16;
    const int step=MulDiv(7,dpi,96),rows=barOnly?0:(h+step-1)/step,columns=(w+step-1)/step;
    std::vector<Pixel> colors;
    for (int y=0;y<rows;++y) for(int x=0;x<columns;++x) {
        const int cy=std::max(0,h-step*rows+step*y+step/2),cx=std::min(w-1,step*x+step/2);
        colors.push_back(static_cast<const Pixel*>(bits)[cy*w+cx]|0xff000000);
    }
    if (rows) palette.bands.push_back(GlassSource::Blur({0,0,w,h},step,rows,columns,std::move(colors)));
    unsigned previews{};
    auto draw=[&](View view,Layout layout,int hot=-1) {
        auto r=layout.bounds.pixels(dpi);
        if (view==View::Dock) {
            glass.DrawTo(dc,{r.left,r.top+top},dpi,m,layout,{hot},palette);
            return;
        }
        if (view==View::Rail) {
            POINT at{r.left,r.top+top};
            // 先构建侧栏遮罩与预览坐标，再将每扇示例窗口填到自己的位置，最后叠上角标。
            auto state=SaveDC(dc);
            IntersectClipRect(dc,0,0,0,0);
            stage.DrawTo(dc,at,layout,m,dpi,{hot},palette);
            RestoreDC(dc,state);
            for (int i=0;i<static_cast<int>(m.windows.size());++i) {
                auto preview=stage.Origin(m.windows[i].handle);
                if (IsRectEmpty(&preview)) continue;
                OffsetRect(&preview,at.x,at.y);
                sample::Miniature(dc,preview,i,true,MulDiv(18,dpi,96));
                ++previews;
            }
            state=SaveDC(dc);
            SetViewportOrgEx(dc,at.x,at.y,nullptr);
            stage.CopyOverlay(dc);
            RestoreDC(dc,state);
            return;
        }
        int state=SaveDC(dc);
        SetViewportOrgEx(dc,r.left,r.top+top,nullptr);
        IntersectClipRect(dc,0,0,r.right-r.left,r.bottom-r.top);
        PaintContent(dc,dpi,view,m,layout,{hot},logo.get(),fonts,&palette,{r.left,r.top+top});
        RestoreDC(dc,state);
    };
    if (batteries) {
        int y=0;
        for (const auto& battery:power) {
            m.battery=battery;
            const int state=SaveDC(dc);
            SetViewportOrgEx(dc,0,y,nullptr);
            PaintContent(dc,dpi,View::MenuBar,m,m.MenuBar(),{},logo.get(),fonts);
            RestoreDC(dc,state);
            y+=MulDiv(28,dpi,96);
        }
    } else if (m.HasStatus()) {
        const auto bar=m.MenuBar();
        const auto button=std::ranges::find(bar.buttons,Action::Network,&Button::action);
        draw(View::MenuBar,bar,panel==15 && button!=bar.buttons.end()?int(button-bar.buttons.begin()):-1);
    }
    if (m.overlay) draw(View::Board,m.Board());
    if (pages) {
        // 同一组交错创建的窗口，分别查看最上端、中间、最下端。
        for (int i=0;i<3;++i) {
            palette.dark=i==1;
            m.SetStagePosition(0,i==2?StageSide::Right:StageSide::Left);
            auto page=m.Rail(true,main,m.height-32,2*i);
            page.bounds.x=16+i*212;
            page.bounds.y+=16;
            draw(View::Rail,page);
        }
    } else if (overview) {
        draw(View::Rail,m.Rail(true,main,m.height,3));
        draw(View::Calendar,CalendarPanel(m));
    } else if (panel==19) draw(View::TrayPanel,m.TrayPanel());
    else if (!barOnly && !previewPanel && !status) {
        for (auto& zone:m.Zones()) draw(View::Zone,zone);
        draw(View::Rail,m.Rail(panel!=10 || !narrow,main,m.height));
    }
    const auto dock=m.Dock();
    const auto downloads=std::ranges::find(dock.buttons,Action::Downloads,&Button::action);
    const int target=panel==2?static_cast<int>(downloads-dock.buttons.begin()):3;
    const bool hover=m.overlay || panel==2;
    if (previewPanel) {
        const auto appButton=std::ranges::find(dock.buttons,3,&Button::index);
        if (appButton==dock.buttons.end()) return 10;
        const int index=int(appButton-dock.buttons.begin());
        const auto zoom=m.Dock(1.,index);
        const auto r=zoom.bounds.pixels(dpi);
        if (!PreviewSample{}.Draw(dc,{r.left,r.top+top},dpi,m,zoom,index,palette,fonts)) return 11;
    } else if (!barOnly && m.showDock) draw(View::Dock,m.Dock(hover?1:0,target),hover?target:-1);
    if (control) draw(View::Control,m.Control());
    if (panel==4) draw(View::Calendar,CalendarPanel(m));
    if (panel==2) {
        m.downloads.assign(m.files.end()-5,m.files.end());
        draw(View::Downloads,m.Downloads(dock.bounds.x+downloads->box.x+downloads->box.w/2));
    }
    GdiFlush();
    int result=(panel==12 && previews!=6) || (pages && previews!=9)?9:0;
    {
        Gdiplus::Bitmap bitmap(w,h,w*4,PixelFormat32bppRGB,static_cast<BYTE*>(bits));
        constexpr CLSID png{0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e}};
        if (bitmap.Save(output.c_str(),&png)!=Gdiplus::Ok) result=2;
    }
    SelectObject(dc,old);
    DeleteObject(image);
    DeleteDC(dc);
    return result;
}
} // namespace
int wmain(int argc,wchar_t** argv) {
    if (argc<2 || argc>5 || std::filesystem::exists(argv[1])) return 3;
    CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token,&input,nullptr)!=Gdiplus::Ok) return 4;
    int dpi=argc>=3?std::clamp(_wtoi(argv[2]),96,240):96;
    auto code=render(dpi,argc>=4 && _wtoi(argv[3]),argc>=5?_wtoi(argv[4]):0,argv[1]);
    Gdiplus::GdiplusShutdown(token);
    CoUninitialize();
    return code;
}
