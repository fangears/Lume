#include "src/Model.h"
#include "src/Motion.h"
#include "Services/StageManager.h"
#include "Services/ShellVisibility.h"
#include <objbase.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>

using namespace lume;
#define CHECK(condition) do { if (!(condition)) throw std::runtime_error(#condition); } while (false)

void Validate(const Model& model,const Layout& layout) {
    CHECK(layout.bounds.x>=0 && layout.bounds.y>=0);
    CHECK(layout.bounds.right()<=model.width && layout.bounds.bottom()<=model.height);
    CHECK(layout.offset>=0 && layout.maxOffset>=layout.offset);
    for (const auto& b : layout.buttons) {
        CHECK(b.box.x>=0 && b.box.w>0 && b.box.h>0 && b.box.right()<=layout.bounds.w);
        int y=b.box.y+b.box.h/2;
        if (b.action==Action::File && !layout.viewport.contains(b.box.x,y)) continue;
        CHECK(b.box.y>=0 && y<layout.bounds.h);
        CHECK(layout.Hit(b.box.x+b.box.w/2,y)==&b-layout.buttons.data());
    }
}
WindowItem Window(size_t n) {
    WindowItem w;
    w.handle=reinterpret_cast<HWND>(n);
    w.title=std::to_wstring(n);
    w.processId=static_cast<DWORD>(n);
    w.monitor=reinterpret_cast<HMONITOR>(UINT_PTR{1});
    return w;
}

void TestVirtualDesktops();
void TestStageManager();
void TestZoneSnap();

void Layouts() {
    Model m;
    m.stageMode=m.autoZones=true;
    m.desktopReady=true;
    for (int w:{400,480,600,768,940,950,1024,1280,1920,2560}) {
        for (int h:{400,600,720,1032,1440}) {
            m.width=w;
            m.height=h;
            Validate(m,m.Board());
            Validate(m,m.Dock());
            Validate(m,m.Rail(true,nullptr,m.height));
            Validate(m,m.Rail(false,nullptr,m.height));
            Validate(m,m.Control());
            Validate(m,m.Downloads(0));
            m.downloads.resize(8);
            Validate(m,m.Downloads(w));
            auto bar=m.MenuBar();
            bar.bounds.y=0;
            Validate(m,bar);
        }
    }
    for (int i=0;i<173;++i) m.files.push_back({std::to_wstring(i),L"file",std::wstring(categories[1+i%5]),{}});
    m.Classify();
    std::vector<WindowItem> windows;
    for (size_t i=1;i<=90;++i) windows.push_back(Window(i));
    m.SetWindows(windows);
    CHECK(m.dockApps.size()==windows.size());
    for (int w:{400,480,720,948,950,1024,1366,2560}) {
        for (int h:{400,600,1032}) {
            m.width=w; m.height=h;
            std::set<int> seen;
            auto zones=m.Zones();
            CHECK(zones.size()==5);
            for (auto layout:zones) {
                auto& z=m.zones.at(layout.zone);
                z.offset=0;
                for (;;) {
                    layout=m.ZoneView(z,layout.bounds);
                    Validate(m,layout);
                    for (const auto& b:layout.buttons) if (b.action==Action::File) {
                        CHECK(m.files[b.index].category==categories[layout.zone]);
                        if (layout.viewport.contains(b.box.x,b.box.y+b.box.h/2)) seen.insert(b.index);
                    }
                    if (layout.offset==layout.maxOffset) break;
                    z.offset+=m.ZoneMetrics().row;
                }
                z.folded=true;
                auto folded=m.ZoneView(z,layout.bounds);
                Validate(m,folded);
                CHECK(folded.collapsed && folded.bounds.h==m.ZoneMetrics().header && folded.buttons.size()==3);
                CHECK(z.Browse(-1) && z.browse==folded.count-1);
                CHECK(z.Browse(1) && z.browse==0);
                CHECK(z.Browse(-1));
                z.folded=false;
                auto opened=m.ZoneView(z,layout.bounds);
                CHECK(z.browse==-1 && opened.offset==opened.maxOffset && !z.Browse(1));
            }
            CHECK(seen.size()==m.files.size());
            for (int i=-1;i<93;++i) {
                m.firstDock=i;
                Validate(m,m.Dock());
                Validate(m,m.Dock(1,3));
                Validate(m,m.Rail(true,nullptr,m.height,i));
            }
            auto box=m.ClampZone({-800,-500,6000,6000});
            CHECK(box.x>=0 && box.y>=0 && box.right()<=w && box.bottom()<=h);
        }
    }
    m.files.clear();
    m.Classify();
    CHECK(m.Zones().size()==1);
    m.SetWindows({Window(3),Window(1),Window(2)});
    CHECK(m.order[0]==Window(1).handle && m.order[2]==Window(3).handle);
    m.SetWindows({Window(4),Window(2)});
    CHECK(m.order.size()==2 && m.order.front()==Window(2).handle && m.windows.front().handle==Window(4).handle);
    auto first=Window(2);
    first.isActive=true;
    m.SetWindows({first,Window(4)});
    first.isActive=false;
    first.stageParked=first.isMinimized=true;
    m.SetWindows({Window(4),first});
    auto mru=m.Rail(true,nullptr,m.height);
    CHECK(mru.buttons.front().index==1 && mru.buttons.front().action==Action::Switch);
    auto a=Window(1),b=Window(2),c=Window(3);
    b.processId=a.processId;
    c.monitor=reinterpret_cast<HMONITOR>(UINT_PTR{2});
    c.processId=a.processId;
    m.displays={a.monitor,c.monitor};
    m.SetWindows({a,b,c});
    auto main=m.Rail(true,a.monitor,m.height);
    CHECK(m.dockApps.size()==3 && main.count==2 && main.buttons.size()==2);
    CHECK(main.buttons.front().action==Action::Switch && main.buttons.front().tip.empty());
    auto d=Window(4),e=Window(5);
    m.SetWindows({a,b,c,d,e});
    CHECK(m.Rail(true,a.monitor,m.height).count==4);
    m.SetWindows({a,b,c});
    auto secondary=m.Rail(true,c.monitor,m.height);
    CHECK(secondary.count==1 && secondary.buttons.back().index==2);
    a.isActive=true;
    m.SetWindows({a,b,c});
    CHECK(m.Rail(true,a.monitor,m.height).count==1 && m.Rail(true,a.monitor,m.height).buttons[0].index==1);
    m.stageMode=true;
    CHECK(m.Rail(true,a.monitor,m.height).count==1 && m.Rail(true,c.monitor,m.height).count==1);
    m.SetWindows({});
    CHECK(m.order.empty() && m.dockApps.empty());
}

void AdjacentZones() {
    // 旧版拖动留下 6 像素间距，一个新建分区在左上，文件夹和应用原本在右侧。
    // 桌面两侧镜像时都应留在第一行，不能让整列下移一格。
    for (bool right:{false,true}) {
        Model m;
        m.stageMode=m.autoZones=true;
        m.width=2560;m.height=984;m.dockBottom=1052;
        m.stageDisplays={{nullptr,13,L"主屏"}};
        if (right) CHECK(m.SetStagePosition(0,StageSide::Right));
        for (int i=0;i<22;++i) m.files.push_back({std::to_wstring(i),L"文件",i<18?L"文件夹":L"应用"});
        m.Classify();
        auto& custom=m.zones.at(m.AddZone(L"项目"));
        auto& folders=m.zones.at(1);
        const int colW=m.ZoneMetrics().maxW;
        custom.placement={right?30+colW+6:m.width-30-colW-6-colW,zoneGap,colW,146};
        folders.offset=93;
        folders.browse=3;
        const auto before=m.Zones(true);
        CHECK(folders.offset==93 && folders.browse==3 && before.size()==3);
        const auto after=m.Zones();
        CHECK(before.size()==after.size());
        for (size_t i=0;i<after.size();++i) {
            CHECK(before[i].buttons.empty() && before[i].zone==after[i].zone &&
                  before[i].bounds==after[i].bounds && before[i].collapsed==after[i].collapsed);
        }
        const auto a=after[0].bounds,b=after[1].bounds,c=after[2].bounds;
        CHECK(a==custom.placement && b.y==a.y && b.x==c.x && c.y==b.bottom()+zoneGap);
        CHECK((right?a.x-b.right():b.x-a.right())==zoneGap);
        custom.placement.y=m.height-12-m.ZoneMetrics().header;
        custom.folded=true;
        CHECK(m.Zones(true).front().bounds.bottom()==m.height-12);
        CHECK(m.Zones().front().bounds.bottom()==m.height-12);
        custom.folded=false;
        CHECK(m.Zones().front().bounds.bottom()==m.height-12);
    }
}
void ResponsiveZones() {
    auto overlap=[](Box a,Box b) {
        return a.x<b.right() && b.x<a.right() && a.y<b.bottom() && b.y<a.bottom();
    };
    auto populate=[](Model& m) {
        m.autoZones=true;
        m.showZones=true;
        constexpr int counts[]{11,20,7,11,7};
        int seq=0;
        for (int c=0;c<5;++c) for (int k=0;k<counts[c];++k)
            m.files.push_back({std::to_wstring(seq++),L"项目",std::wstring(categories[c+1]),{}});
        m.Classify();
    };
    // 高缩放笔记本（1080p@175% / 2.5K@225%）且开启左侧台前调度：5 个分区全部容纳在安全区内且互不重叠。
    {
        Model m;
        m.width=1097;m.height=589;m.dockBottom=657;
        m.stageMode=true;m.stageInsetLeft=186;
        m.stageDisplays={{nullptr,101,L"主屏"}};
        populate(m);
        CHECK(m.ZoneMetrics().compact);
        const auto layouts=m.Zones();
        CHECK(layouts.size()==5);
        for (size_t i=0;i<layouts.size();++i) {
            const auto b=layouts[i].bounds;
            CHECK(b.x>=186+zoneGap && b.right()<=m.width && b.y>=zoneGap && b.bottom()<=m.height);
            CHECK(b.w<=308 && b.h<=m.height/2);
            for (size_t j=i+1;j<layouts.size();++j) CHECK(!overlap(b,layouts[j].bounds));
        }
    }
    // 1080p@150%（1280x664）右侧台前调度同样避让右侧安全区。
    {
        Model m;
        m.width=1280;m.height=664;m.dockBottom=732;
        m.stageMode=true;m.stageInsetRight=186;
        m.stageDisplays={{nullptr,102,L"主屏"}};
        CHECK(m.SetStagePosition(0,StageSide::Right));
        populate(m);
        const auto layouts=m.Zones();
        CHECK(layouts.size()==5);
        for (size_t i=0;i<layouts.size();++i) {
            const auto b=layouts[i].bounds;
            CHECK(b.x>=12 && b.right()<=m.width-186-zoneGap && b.y>=zoneGap && b.bottom()<=m.height);
            CHECK(b.w<=308);
            for (size_t j=i+1;j<layouts.size();++j) CHECK(!overlap(b,layouts[j].bounds));
        }
    }
    // 大屏（1920x1024）自动采用标准密度，单分区宽度不超过 348。
    {
        Model m;
        m.width=1920;m.height=1024;m.dockBottom=1092;
        populate(m);
        CHECK(!m.ZoneMetrics().compact);
        const auto layouts=m.Zones();
        CHECK(layouts.size()==5);
        for (const auto& l:layouts) CHECK(l.bounds.w<=348);
        m.zoneDensity=ZoneDensity::Compact;
        CHECK(m.ZoneMetrics().compact);
        m.zoneDensity=ZoneDensity::Standard;
        CHECK(!m.ZoneMetrics().compact);
    }
}
void TestZoneSort();
void ZoneSettings() {
    TestZoneSort();
    AdjacentZones();
    ResponsiveZones();
    TestZoneSnap();
    namespace fs=std::filesystem;
    Model model;
    CHECK(model.showDock && model.showMenuBar && model.hideTaskbar && model.autoZones);
    CHECK(!model.showZones && !model.stageMode);
    CHECK(model.missionKeys==defaultMissionKeys && model.genieEffect && model.missionMotion);
    CHECK(model.missionPinned && model.missionGestures && model.tabPreviews);
    MissionKey temp{};
    for (const auto* bad:{L"",L"000",L"00000",L"00GG",L"0800",L"00FF",L"0041",L"0441",L"0344",L"0357",L"037B",L"0173"})
        CHECK(!temp.Parse(bad) && !temp.key);
    CHECK(temp.Parse(L"024B") && temp.Label()==L"Ctrl + K");
    model.missionKeys={temp,MissionKey{}};
    model.missionMotion=model.genieEffect=false;
    model.missionPinned=model.missionGestures=model.tabPreviews=false;
    model.autoZones=true;
    model.files={{L"样品 1.txt",L"样品",L"文档",{}},{L"测试",L"测试",L"文件夹",{}}};
    model.Classify();
    CHECK(!model.Assign(L"不存在",1));
    CHECK(!model.AddZone(L"\t"));
    auto id=model.AddZone(L"项目 A & B");
    CHECK(id>=firstCustom && model.Assign(model.files[0].path,id));
    CHECK(model.zones.at(id).files.size()==1 && model.zones.at(3).files.empty());
    CHECK(model.Assign(model.files[1].path,3));
    CHECK(model.zones.at(3).files.size()==1);
    model.zones.at(id).folded=true;
    model.zones.at(id).placement={110,125,405,318};
    model.hideTaskbar=false;
    model.stageMode=true;
    model.stageDisplays={{nullptr,0x3131,L"主屏"},{nullptr,0xf52f71afc533827dULL,L"屏幕 2"}};
    CHECK(model.ReserveStage(0) && model.ReserveStage(1) && !model.ReserveStage(2));
    CHECK(model.ToggleReserve(1) && !model.ReserveStage(1) && !model.ToggleReserve(2));
    CHECK(model.StagePosition(0)==StageSide::Auto && !model.SetStagePosition(2,StageSide::Left));
    CHECK(model.SetStagePosition(0,StageSide::Left) && model.SetStagePosition(1,StageSide::Right));
    CHECK(!model.SetStagePosition(0,StageSide::Left) && !model.SetStagePosition(1,static_cast<StageSide>(42)));
    auto path=fs::current_path()/(L"zones-"+std::to_wstring(GetCurrentProcessId())+L".layout");
    CHECK(!fs::exists(path));
    CHECK(model.zoneStyle==ZoneStyle::Frosted);
    CHECK(model.Save(path.wstring()));
    Model copy;
    copy.files=model.files;
    CHECK(copy.Load(path.wstring()));
    CHECK(copy.missionKeys==model.missionKeys && !copy.genieEffect && !copy.missionMotion);
    CHECK(!copy.missionPinned && !copy.missionGestures && !copy.tabPreviews);
    copy.stageDisplays={model.stageDisplays[1],model.stageDisplays[0]};
    CHECK(copy.StagePosition(0)==StageSide::Right && copy.StagePosition(1)==StageSide::Left);
    CHECK(copy.StageOnRight(0) && !copy.StageOnRight(1) && copy.stageSides==model.stageSides);
    CHECK(copy.SetStagePosition(0,StageSide::Auto) && copy.SetStagePosition(1,StageSide::Auto));
    CHECK(copy.stageSides.empty());
    CHECK(!copy.ReserveStage(0) && copy.ReserveStage(1) && copy.useFullWidth==model.useFullWidth);
    CHECK(copy.ToggleReserve(0) && copy.useFullWidth.empty());
    CHECK(copy.zones.at(id).folded && copy.zones.at(id).placement==model.zones.at(id).placement);
    CHECK(copy.zones.at(id).title==model.zones.at(id).title && !copy.hideTaskbar && copy.stageMode);
    CHECK(copy.assigned==model.assigned && copy.zones.at(id).files.size()==1);
    copy.Arrange();
    CHECK(copy.zones.at(id).placement==Box{} && copy.zones.at(id).folded);
    CHECK(copy.RemoveZone(id) && !copy.RemoveZone(1));
    CHECK(copy.assigned.size()==1 && copy.zones.at(3).files.size()==2);
    CHECK(copy.Assign(model.files[1].path,0));
    CHECK(copy.assigned.empty() && copy.zones.at(3).files.size()==1);
    CHECK(copy.dockScreens && copy.dockDesktops && copy.dockMagnify && copy.stageAnimations &&
          copy.parkOnDesktop && copy.zoneCounts && copy.autoUpdate);
    CHECK(copy.dockStyle==DockStyle::Frosted && copy.dockZoom==175);
    copy.dockScreens=copy.dockDesktops=copy.dockMagnify=false;
    copy.stageAnimations=copy.parkOnDesktop=copy.zoneCounts=copy.autoUpdate=false;
    copy.zoneStyle=ZoneStyle::Dark;
    CHECK(copy.Save(path.wstring()));
    Model restored=model;
    CHECK(restored.Load(path.wstring()));
    CHECK(restored.zoneStyle==ZoneStyle::Dark);
    copy.zoneStyle=ZoneStyle::Light;
    CHECK(copy.Save(path.wstring()) && restored.Load(path.wstring()));
    CHECK(restored.zoneStyle==ZoneStyle::Light);
    CHECK(restored.stageSides.empty() && restored.StagePosition(0)==StageSide::Auto);
    CHECK(!restored.dockScreens && !restored.dockDesktops && !restored.dockMagnify &&
          !restored.stageAnimations && !restored.parkOnDesktop && !restored.zoneCounts && !restored.autoUpdate);
    for (auto style:{DockStyle::Transparent,DockStyle::Frosted,DockStyle::Opaque}) for (auto zoom:dockZoomLevels) {
        copy.dockStyle=style;
        copy.dockZoom=zoom;
        CHECK(copy.Save(path.wstring()) && restored.Load(path.wstring()));
        CHECK(restored.dockStyle==style && restored.dockZoom==zoom && !restored.dockMagnify);
        CHECK(restored.zoneStyle==ZoneStyle::Light);
    }
    CHECK((std::ofstream(path)<<"Lume-2 1 1 0\nOff\tdockMagnify\nDockStyle\tUnknown\nDockZoom\t200x\n"
                                 "DockZoom\t100\nDockZoom\t9999999999999999\n").good());
    CHECK(restored.Load(path.wstring()) && !restored.dockMagnify);
    CHECK(restored.dockStyle==DockStyle::Frosted && restored.dockZoom==defaultDockZoom);
    CHECK(model.Save(path.wstring()) && restored.Load(path.wstring()));
    CHECK(restored.zoneStyle==ZoneStyle::Frosted);
    CHECK(restored.dockStyle==DockStyle::Frosted && restored.dockZoom==defaultDockZoom);
    CHECK(restored.dockScreens && restored.dockDesktops && restored.dockMagnify &&
          restored.stageAnimations && restored.parkOnDesktop && restored.zoneCounts && restored.autoUpdate);
    CHECK(fs::remove(path));
    while (model.zones.size()<64) CHECK(model.AddZone(L"备用")>0);
    CHECK(!model.AddZone(L"超出上限") && std::ranges::none_of(model.Board().buttons,
        [](const Button& b){return b.action==Action::NewZone;}));
    CHECK(model.RemoveZone(id) && std::ranges::any_of(model.Board().buttons,
        [](const Button& b){return b.action==Action::NewZone;}));
    // 验证统一默认值恢复与完全初始化。
    Model resetTest;
    resetTest.files={{L"C:\\Desktop\\a.txt",L"a.txt",L"文档",{}}};
    resetTest.showDock=false;
    resetTest.showZones=true;
    resetTest.stageMode=true;
    resetTest.dockStyle=DockStyle::Opaque;
    resetTest.zoneStyle=ZoneStyle::Dark;
    resetTest.dockZoom=200;
    CHECK(resetTest.AddPin({L"C:\\Demo\\app.exe",{},L"示例"}));
    const int customId=resetTest.AddZone(L"自建");
    CHECK(customId>=firstCustom && resetTest.Assign(resetTest.files[0].path,customId));
    resetTest.ResetDefaults(ResetMode::Defaults);
    CHECK(resetTest.showDock && resetTest.showMenuBar && resetTest.hideTaskbar && resetTest.autoZones);
    CHECK(!resetTest.showZones && !resetTest.stageMode);
    CHECK(resetTest.dockStyle==DockStyle::Frosted && resetTest.zoneStyle==ZoneStyle::Frosted &&
          resetTest.dockZoom==defaultDockZoom && resetTest.PinnedCount()==1 &&
          resetTest.zones.contains(customId) && resetTest.assigned.size()==1);
    resetTest.ResetDefaults(ResetMode::Full);
    CHECK(resetTest.showDock && !resetTest.showZones && !resetTest.stageMode &&
          resetTest.PinnedCount()==0 && !resetTest.zones.contains(customId) && resetTest.assigned.empty());
}

void MotionTests() {
    Motion m;
    m.Begin(0.,1.,180);
    CHECK(m.Value(m.began)==0.);
    CHECK(m.Value(m.began+std::chrono::milliseconds(90))>.8);
    CHECK(m.Value(m.began+std::chrono::milliseconds(181))==1.);
    m.Begin(1,0,0);
    CHECK(m.Value(m.began)==0.);
    CHECK(ShellVisibility::Guard(L"--shell-guard=-1")==4);
    CHECK(ShellVisibility::Guard(L"--shell-guard=0")==4);
}

void WindowRecovery() {
    const RECT primary{0,0,1920,1040};
    const RECT secondary{-1600,40,0,1000};
    CHECK(!RecoveryRect({100,60,900,660},primary));
    CHECK(!RecoveryRect({-1200,80,-400,680},secondary));
    CHECK(!RecoveryRect({-200,100,600,700},primary));
    CHECK(!RecoveryRect({2200,80,2200,680},primary));
    CHECK(!RecoveryRect({2200,80,3000,680},{}));

    const auto check=[](RECT window,RECT work,RECT expected) {
        const auto result=RecoveryRect(window,work);
        CHECK(result && EqualRect(&*result,&expected));
        CHECK(!RecoveryRect(*result,work));
    };
    const RECT centered{560,220,1360,820};
    check({2200,80,3000,680},primary,centered);
    check({1918,1038,2718,1638},primary,centered);
    check({100,-200,900,400},primary,centered);
    check({-3000,80,-2200,680},secondary,{-1200,220,-400,820});
    check({2300,80,4860,1520},primary,primary);
}

void Services() {
    WindowService w;
    CHECK(!w.Activate(nullptr));
    w.Minimize(nullptr);
    auto apps=w.Snapshot();
    for (auto& a : apps) {
        CHECK(a.processId && a.processId!=GetCurrentProcessId() && a.handle && !a.title.empty());
    }
    DesktopService d;
    auto items=d.Snapshot();
    for (const auto& item : items) {
        CHECK(!item.name.empty() && !item.path.empty());
        CHECK(std::find(categories.begin()+1,categories.end(),item.category)!=categories.end());
    }
    for (int i=0;i<10;++i) {
        d.Watch(nullptr,0);
        d.Snapshot();
        w.Snapshot();
    }
    DWORD before=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
    for (int i=0;i<100;++i) { d.Snapshot(); w.Snapshot(); }
    CHECK(GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS)<=before+30);
    std::cout<<"Desktop items "<<items.size()<<", windows "<<apps.size()<<"\n";
}

void DirectoryChanges() {
    namespace fs=std::filesystem;
    const fs::path root=fs::current_path()/(L"lume-test-"+std::to_wstring(GetCurrentProcessId()));
    CHECK(fs::create_directory(root));
    const auto file=root/L"笔记.md";
    const auto image=root/L"封面.PNG";
    const auto link=root/L"链接.url";
    const auto hidden=root/L"下载.tmp";
    const auto folder=root/L"资料";
    HWND target=CreateWindowW(L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,nullptr,nullptr);
    CHECK(target);
    constexpr UINT notify=WM_APP+64;
    {
        DesktopService d({root.wstring()});
        CHECK(d.Snapshot().empty());
        d.Watch(target,notify);
        CHECK(fs::create_directory(folder));
        CHECK((std::ofstream(file,std::ios::binary)<<"test").good());
        CHECK(std::ofstream(image).good());
        CHECK(std::ofstream(link).good());
        CHECK(std::ofstream(hidden).good());
        MSG msg{};
        const auto deadline=GetTickCount64()+2000;
        bool received=false;
        do {
            if (PeekMessageW(&msg,target,notify,notify,PM_REMOVE)) { received=true; break; }
            MsgWaitForMultipleObjects(0,nullptr,FALSE,50,QS_POSTMESSAGE);
        } while (GetTickCount64()<deadline);
        CHECK(received);
        auto files=d.Snapshot();
        CHECK(files.size()==4);
        CHECK(files[0].category==L"文件夹" && files[0].name==L"资料");
        CHECK(files[1].category==L"应用" && files[1].name==L"链接");
        CHECK(files[2].category==L"文档" && files[2].name==L"笔记.md");
        CHECK(files[2].size==4 && files[2].modified && files[2].created);
        const auto changed=files[2].modified;
        CHECK((std::ofstream(file,std::ios::binary)<<"edited").good());
        fs::last_write_time(file,fs::file_time_type::clock::now()+std::chrono::minutes(1));
        auto updated=d.Snapshot();
        CHECK(updated[2].size==6 && updated[2].modified>changed && updated[2].created==files[2].created);
        CHECK(files[3].category==L"图片" && files[3].name==L"封面.PNG");
        bool complete{};
        CHECK(d.Snapshot(false,&complete).size()==4 && complete);
        DesktopService missing({root.wstring(),(root/L"missing").wstring()});
        CHECK(missing.Snapshot(false,&complete).empty() && !complete);
        d.ReleaseIcons();
        CHECK(d.Snapshot(true,&complete).size()==4 && complete);
        CHECK(DesktopService::RecentDownloads(root.wstring()).size()==4);
        for (int i=1;i<=10;++i) {
            auto path=root/(L"recent-"+std::to_wstring(i)+L".txt");
            CHECK(std::ofstream(path).good());
            fs::last_write_time(path,fs::file_time_type::clock::now()+std::chrono::hours(i));
        }
        auto newest=DesktopService::RecentDownloads(root.wstring());
        CHECK(newest.size()==8 && newest.front().name==L"recent-10.txt" && newest.back().name==L"recent-3.txt");
        for (int i=1;i<=10;++i) CHECK(fs::remove(root/(L"recent-"+std::to_wstring(i)+L".txt")));
        d.Watch(nullptr,0);
        while (PeekMessageW(&msg,target,notify,notify,PM_REMOVE)) {}
        for (const auto& entry : {file,image,link,hidden,folder}) CHECK(fs::remove(entry));
        CHECK(d.Snapshot().empty());
        CHECK(!PeekMessageW(&msg,target,notify,notify,PM_REMOVE));
    }
    CHECK(fs::remove(root));
    DestroyWindow(target);
}
void TestDockMotion();
void TestTransition();
void GenieTests();
void MissionTests();
void TestGlassSource();
void TestDockGlass();
void TestFrameClock();
void TestScreenLayout();
void TestStageView();
void TestTopPanels();
void TestUpdateView();
void TestTrayService();
void TestContextMenus();
void TestDockTargets();
void TestDockReorder();
int main() {
    const auto hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    try { Layouts(); ZoneSettings(); MotionTests(); TestDockMotion(); TestTransition(); GenieTests(); MissionTests(); TestGlassSource(); TestDockGlass(); TestScreenLayout(); TestStageView(); TestTopPanels(); TestUpdateView(); TestTrayService(); TestContextMenus(); TestDockTargets(); TestDockReorder(); TestFrameClock(); WindowRecovery(); DirectoryChanges(); Services(); TestVirtualDesktops(); TestStageManager(); }
    catch (const std::exception& e) { std::cerr<<e.what()<<"\n"; return 1; }
    if (SUCCEEDED(hr)) CoUninitialize();
    std::cout<<"Passed\n";
}
