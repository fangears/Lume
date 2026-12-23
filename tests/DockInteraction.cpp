// 程序坞、台前调度与分区命名框只在独立桌面测试，不切换用户桌面。
#include "src/App.h"
#include <VersionHelpers.h>
#include <imm.h>
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <source_location>
#include <stdexcept>

// 在私有桌面控制外壳何时可用。只定位本测试创建的窗口，绝不接管资源管理器。
namespace fixture {
HWND host{};
HWND shell() {return host;}
}
#define GetShellWindow fixture::shell
#include "Services/ShellVisibility.cpp"
#undef GetShellWindow

namespace lume {
namespace {
constexpr wchar_t signalName[]=L"LUME_DOCK_TEST_CHILD";
void verify(bool ok,std::source_location loc=std::source_location::current()) {
    if (!ok) throw std::runtime_error("桌面交互失败，第 "+std::to_string(loc.line())+" 行");
}
const Button& item(const Layout& layout,int slot) {
    const auto it=std::ranges::find(layout.buttons,slot,&Button::dockSlot);
    verify(it!=layout.buttons.end());
    return *it;
}
POINT at(Box b,int dpi) {
    const auto r=b.pixels(dpi);
    return {(r.left+r.right)/2,(r.top+r.bottom)/2};
}
struct PrivateSettings {
    std::filesystem::path path=std::filesystem::temp_directory_path()/
        (L"LumeDockTest-"+std::to_wstring(GetCurrentProcessId())+L".layout");
    PrivateSettings() {verify(!std::filesystem::exists(path));}
    ~PrivateSettings() {std::error_code ec;std::filesystem::remove(path,ec);}
};
// 输入线程默认使用进程的启动桌面。为整个测试子进程指定隔离桌面，并复现静默启动。
bool checkHiddenStartup(std::wstring desktop) {
    wchar_t path[2049]{},cmd[]=L"LumeDockCheck --zone-name";
    if (!GetModuleFileNameW(nullptr,path,2049)) return false;
    STARTUPINFOW si{sizeof(si)};
    si.lpDesktop=desktop.data();
    si.dwFlags=STARTF_USESHOWWINDOW|STARTF_USESTDHANDLES;
    si.hStdInput=GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput=GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError=GetStdHandle(STD_ERROR_HANDLE);
    si.wShowWindow=SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(path,cmd,nullptr,nullptr,TRUE,CREATE_NO_WINDOW,nullptr,nullptr,&si,&pi)) return false;
    CloseHandle(pi.hThread);
    DWORD code{};
    const bool ok=WaitForSingleObject(pi.hProcess,15000)==WAIT_OBJECT_0 && GetExitCodeProcess(pi.hProcess,&code) && !code;
    if (!ok) std::fprintf(stderr,"zone-name test process failed, exit %lu\n",code);
    CloseHandle(pi.hProcess);
    return ok;
}
// 切换缩放后立即打印真实对话框，避免只验证静止画面而漏掉旧尺寸的按钮残影。
void checkNameFrame(HWND dialog,RECT suggested,int dpi) {
    SendMessageW(dialog,WM_DPICHANGED,MAKELONG(dpi,dpi),reinterpret_cast<LPARAM>(&suggested));
    RECT client{},outer{};
    verify(GetClientRect(dialog,&client) && GetWindowRect(dialog,&outer));
    verify(client.right==outer.right-outer.left && client.bottom==outer.bottom-outer.top);
    std::vector<RECT> boxes;
    for (int id:{102,103,104,IDOK,IDCANCEL}) {
        RECT r{},intersection{};
        const auto child=GetDlgItem(dialog,id);
        verify(IsWindowVisible(child) && GetWindowRect(child,&r));
        verify(WindowFromPoint({(r.left+r.right)/2,(r.top+r.bottom)/2})==child);
        MapWindowPoints(nullptr,dialog,reinterpret_cast<POINT*>(&r),2);
        verify(IntersectRect(&intersection,&client,&r) && EqualRect(&intersection,&r));
        for (const auto& other:boxes) verify(!IntersectRect(&intersection,&other,&r));
        boxes.push_back(r);
    }
    auto dc=CreateCompatibleDC(nullptr);
    BITMAPINFO bi{};
    bi.bmiHeader={sizeof(BITMAPINFOHEADER),client.right,-client.bottom,1,32,BI_RGB};
    void* data{};
    auto bitmap=CreateDIBSection(dc,&bi,DIB_RGB_COLORS,&data,nullptr,0);
    verify(dc && bitmap && data);
    auto old=SelectObject(dc,bitmap);
    // 同步打印新尺寸下的客户区。隔离桌面上的完整合成缓冲可能仍是上一帧。
    const bool printed=PrintWindow(dialog,dc,PW_CLIENTONLY)!=FALSE;
    GdiFlush();
    auto pixel=[&](int x,int y) {return static_cast<DWORD*>(data)[y*client.right+x]&0xffffff;};
    const auto base=pixel(client.right/2,5);
    HIGHCONTRASTW hc{sizeof(hc)};
    const bool contrast=SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0) && (hc.dwFlags&HCF_HIGHCONTRASTON);
    bool complete=printed;
    for (size_t i=2;i<boxes.size();++i) {
        const auto& r=boxes[i];
        int changed=0,black=0;
        for (int y=r.top;y<r.bottom;++y) for (int x=r.left;x<r.right;++x) {
            const auto color=pixel(x,y);
            if (color!=base) ++changed;
            if (!color) ++black;
        }
        const int area=(r.right-r.left)*(r.bottom-r.top);
        if (changed<=area/100 || (!contrast && black>=area/50)) {
            std::fprintf(stderr,"dialog dpi=%d button=%zu changed=%d black=%d total=%d\n",dpi,i,changed,black,area);
            complete=false;
        }
    }
    SelectObject(dc,old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    verify(complete);
}
void enumerate(Model& m) {
    EnumDisplayMonitors(nullptr,nullptr,[](HMONITOR screen,HDC,LPRECT,LPARAM data)->BOOL {
        auto& screens=*reinterpret_cast<std::vector<HMONITOR>*>(data);
        MONITORINFO info{sizeof(info)};
        if (GetMonitorInfoW(screen,&info)) {
            if (info.dwFlags&MONITORINFOF_PRIMARY) screens.insert(screens.begin(),screen);
            else screens.push_back(screen);
        }
        return TRUE;
    },reinterpret_cast<LPARAM>(&m.displays));
}
// 使用隔离桌面中本线程的真实窗口，不改变用户桌面的前台。窗口身份分别模拟两个应用，
// 监视器、焦点和最小化状态均来自系统。单屏设备仍会运行常规的多屏模型测试。
void checkMonitorFocus() {
    Model m;
    m.stageMode=true;
    enumerate(m);
    if (m.displays.size()<2) {std::puts("physical dual-monitor check unavailable");return;}
    std::vector<WindowItem> items(2);
    for (int i=0;i<2;++i) {
        MONITORINFO info{sizeof(info)};
        verify(GetMonitorInfoW(m.displays[i],&info)!=FALSE);
        const auto& r=info.rcMonitor;
        auto& w=items[i];
        w.appName=L"临时窗口 "+std::to_wstring(i);
        w.exePath=L"C:\\Demo\\Test"+std::to_wstring(i)+L".exe";
        w.handle=CreateWindowExW(WS_EX_APPWINDOW,L"STATIC",w.appName.c_str(),WS_OVERLAPPEDWINDOW,
            (r.left+r.right)/2-126,(r.top+r.bottom)/2-100,252,200,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        verify(w.handle!=nullptr);
        GetWindowThreadProcessId(w.handle,&w.processId);
        ShowWindow(w.handle,SW_SHOWNOACTIVATE);
    }
    auto refresh=[&](int focus) {
        SetActiveWindow(items[focus].handle);
        const auto current=GetActiveWindow();
        verify(current==items[focus].handle);
        auto next=items;
        for (int i=0;i<2;++i) {
            auto& w=next[i];
            w.monitor=MonitorFromWindow(w.handle,MONITOR_DEFAULTTONULL);
            verify(w.monitor==m.displays[i] && IsWindowVisible(w.handle));
            w.isActive=w.handle==current;
            w.isMinimized=IsIconic(w.handle)!=FALSE;
        }
        m.PreserveFront(next,nullptr,false);
        m.SetWindows(std::move(next));
        verify(m.DockCount()+m.minimized.size()==2 && m.Dock().count==2);
        for (int i=0;i<2;++i) {
            const auto screen=m.displays[i];
            const auto rail=m.Rail(true,screen,640);
            if (IsIconic(items[i].handle)) verify(!m.FrontOn(screen) && !rail.count && m.minimized.size()==1);
            else verify(m.FrontOn(screen)==&m.windows[i] && !rail.count);
        }
    };
    for (int i=0;i<100;++i) refresh(i%2);
    for (int i=0;i<2;++i) {
        ShowWindow(items[i].handle,SW_SHOWMINNOACTIVE);
        verify(IsIconic(items[i].handle)!=FALSE);
        refresh(1-i);
        ShowWindow(items[i].handle,SW_RESTORE);
        verify(!IsIconic(items[i].handle));
        refresh(i);
        refresh(1-i);
    }
    for (const auto& w:items) DestroyWindow(w.handle);
    std::puts("physical monitors=2, native focus changes=100, minimize/restore=2, duplicate cards=0");
}
}
struct PanelTest {
    PrivateSettings settings;
    App app;
    Surface& dock=app.dock_;
    Model& m=app.model_;
    std::wstring self;
    void zoneName() {
        m.showZones=m.autoZones=app.watchingFiles_=true;
        app.settings_=settings.path.wstring();
        app.work_={0,0,980,740};
        m.width=980;m.height=740;m.desktopReady=true;
        app.palette_.transparent=false;
        app.animations_=false;
        verify(app.Create(app.board_,L"Lume.DockCheck.Board",L""));
        verify(app.Create(dock,L"Lume.DockCheck.Dock",L""));
        verify(app.Create(app.bar_,L"Lume.DockCheck.Bar",L""));
        verify(app.Create(app.rail_,L"Lume.DockCheck.Rail",L""));
        const auto count=m.zones.size();
        auto wait=[&](auto done,std::source_location loc=std::source_location::current()) {
            const auto deadline=GetTickCount64()+2500;
            while (!done()) {
                if (GetTickCount64()>=deadline) {
                    auto h=app.input_.dialog.load();
                    std::fprintf(stderr,"name=%p edit=%p visible=%d iconic=%d\n",h,GetDlgItem(h,102),IsWindowVisible(h),IsIconic(h));
                    verify(false,loc);
                }
                MSG msg{};
                while (PeekMessageW(&msg,app.board_.hwnd,nameDone,nameDone,PM_REMOVE)) DispatchMessageW(&msg);
                Sleep(5);
            }
        };
        auto exposed=[](HWND h) {
            RECT r{};
            return IsWindowVisible(h) && GetWindowRect(h,&r) &&
                WindowFromPoint({(r.left+r.right)/2,(r.top+r.bottom)/2})==h;
        };
        auto shown=[&](std::source_location loc=std::source_location::current()) {
            HWND dialog{};
            wait([&] {
                dialog=app.input_.dialog.load();
                if (!dialog || IsIconic(dialog)) return false;
                const auto edit=GetDlgItem(dialog,102);
                GUITHREADINFO info{sizeof(info)};
                const auto thread=GetWindowThreadProcessId(dialog,nullptr);
                return thread!=GetCurrentThreadId() && GetGUIThreadInfo(thread,&info) &&
                       info.hwndFocus==edit && exposed(edit);
            },loc);
            return dialog;
        };
        auto finish=[&](HWND dialog,int command) {
            verify(PostMessageW(dialog,WM_COMMAND,command,0)!=FALSE);
            wait([&]{return !app.input_.worker.joinable();});
            verify(!IsWindow(dialog) && !app.input_.dialog);
        };
        app.OpenSettings();
        verify(app.preferences_ && IsWindowVisible(app.settingsWindow_));
        auto& view=*app.preferences_;
        view.page=SettingsView::Page::Zones;
        app.RefreshSettings();
        auto row=std::ranges::find(view.rows,SettingsView::Option::NewZone,&SettingsView::Row::option);
        verify(row!=view.rows.end() && row->enabled);
        view.Scroll(view.limit);
        const auto dpi=GetDpiForWindow(app.settingsWindow_);
        const auto pt=at(row->area,dpi);
        const auto point=MAKELPARAM(pt.x,pt.y-MulDiv(view.scroll,dpi,96));
        SendMessageW(app.settingsWindow_,WM_LBUTTONDOWN,MK_LBUTTON,point);
        SendMessageW(app.settingsWindow_,WM_LBUTTONUP,0,point);
        verify(app.input_.worker.joinable());
        auto dialog=shown();
        const auto edit=GetDlgItem(dialog,102);
        auto checkNameDialog=[&](bool rename) {
            wchar_t text[32]{};
            GetDlgItemTextW(dialog,103,text,32);
            verify(std::wstring_view(text)==L"分区名称");
            GetDlgItemTextW(dialog,IDOK,text,32);
            verify(std::wstring_view(text)==(rename?L"保存":L"创建"));
            const auto input=GetDlgItem(dialog,102);
            verify(GetNextDlgTabItem(dialog,input,FALSE)==GetDlgItem(dialog,IDOK));
            verify(GetNextDlgTabItem(dialog,input,TRUE)==GetDlgItem(dialog,IDCANCEL));
            verify(SendMessageW(input,EM_GETLIMITTEXT,0,0)==36);
            RECT initial{};
            MONITORINFO info{sizeof(info)};
            verify(GetWindowRect(dialog,&initial) && GetMonitorInfoW(MonitorFromWindow(dialog,MONITOR_DEFAULTTONULL),&info));
            const auto& work=info.rcWork;
            verify(std::abs(initial.left+initial.right-work.left-work.right)<=1);
            verify(std::abs(initial.top+initial.bottom-work.top-work.bottom)<=1);
            const int native=GetDpiForWindow(dialog);
            RECT suggested{work.left+6,work.top+6,work.right-6,work.bottom-6};
            for (int dpi:{96,120,144,192,120,96}) checkNameFrame(dialog,suggested,dpi);
            checkNameFrame(dialog,initial,native);
        };
        // 消息队列空闲后系统仍可能执行第一次显示，不能只检测到一帧可见。
        Sleep(80);
        checkNameDialog(false);
        verify(exposed(edit) && SendMessageW(edit,EM_GETSEL,0,0)==MAKELONG(0,4));
        for (auto c:std::wstring_view(L"  测分区  ")) SendMessageW(edit,WM_CHAR,c,1);
        SendMessageW(edit,EM_SETSEL,3,3);
        ShowWindow(dialog,SW_HIDE);
        verify(!IsWindowVisible(dialog));
        app.ZoneName();
        verify(shown()==dialog);
        verify(SendMessageW(edit,EM_GETSEL,0,0)==MAKELONG(3,3));
        // 托管构建机使用服务器系统的非交互会话。其窗口还原后不保证获得
        // 输入焦点。仍然验证最小化、还原、输入、提交以及后续的所有命中。
        ShowWindow(dialog,SW_SHOWMINNOACTIVE);
        verify(IsIconic(dialog)!=FALSE);
        app.ZoneName();
        if (IsWindowsServer() && GetEnvironmentVariableW(L"GITHUB_ACTIONS",nullptr,0)) {
            wait([&]{return IsWindowVisible(dialog) && !IsIconic(dialog);});
            verify(app.input_.dialog.load()==dialog && IsWindowVisible(edit));
            std::puts("Hosted Windows Server: restored dialog without requiring foreground focus");
        } else verify(shown()==dialog);
        // 按队列顺序，在所有重复打开请求之后，从原光标位置继续输入。
        for (int i=0;i<5;++i) app.ZoneName();
        verify(PostMessageW(edit,WM_CHAR,L'试',1)!=FALSE);
        finish(dialog,IDOK);
        verify(m.zones.size()==count+1 && m.zones.at(firstCustom).title==L"测试分区");
        const auto zone=app.zones_.at(firstCustom)->hwnd;
        verify(app.active_ && exposed(zone));

        // 直接点击外观分段，复用已打开的窗口，并检查每次保存后的实际样式。
        app.palette_.transparent=true;
        RECT before{};
        verify(GetWindowRect(zone,&before)!=FALSE);
        for (const auto style:{ZoneStyle::Light,ZoneStyle::Dark,ZoneStyle::Frosted}) {
            auto option=std::ranges::find_if(view.rows,[&](const SettingsView::Row& r){
                return r.option==SettingsView::Option::Appearance && r.index==int(style);
            });
            verify(option!=view.rows.end() && option->enabled);
            view.Scroll(-view.limit);
            const auto p=at(option->area,dpi);
            const auto click=MAKELPARAM(p.x,p.y);
            SendMessageW(app.settingsWindow_,WM_LBUTTONDOWN,MK_LBUTTON,click);
            SendMessageW(app.settingsWindow_,WM_LBUTTONUP,0,click);
            verify(m.zoneStyle==style && app.zones_.at(firstCustom)->hwnd==zone);
            BYTE opacity{};
            RECT after{};
            verify(GetLayeredWindowAttributes(zone,nullptr,&opacity,nullptr) && opacity==(style==ZoneStyle::Frosted?242:255));
            verify(GetWindowRect(zone,&after) && EqualRect(&before,&after) && IsWindowVisible(zone));
            app.Save();
            Model copy;
            verify(copy.Load(app.settings_) && copy.zoneStyle==style && copy.zones.at(firstCustom).title==L"测试分区");
        }
        app.palette_.dark=true;
        app.ZoneName(firstCustom);
        dialog=shown();
        checkNameDialog(true);
        wchar_t text[64]{};
        GetWindowTextW(dialog,text,64);
        verify(std::wstring_view(text)==L"重命名分区");
        GetDlgItemTextW(dialog,102,text,64);
        verify(std::wstring_view(text)==L"测试分区");
        verify(SetDlgItemTextW(dialog,102,L"最新分区")!=FALSE);
        verify(PostMessageW(GetDlgItem(dialog,102),WM_KEYDOWN,VK_RETURN,1)!=FALSE);
        wait([&]{return !app.input_.worker.joinable();});
        verify(m.zones.size()==count+1 && m.zones.at(firstCustom).title==L"最新分区" && IsWindowVisible(zone));
        const auto board=app.board_.hwnd;
        const auto& buttons=app.board_.layout.buttons;
        const auto add=std::ranges::find(buttons,Action::NewZone,&Button::action);
        verify(add!=buttons.end());
        const auto target=at(add->box,app.dpi_);
        SendMessageW(board,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(target.x,target.y));
        SendMessageW(board,WM_LBUTTONUP,0,MAKELPARAM(target.x,target.y));
        dialog=shown();
        for (auto blank:{L"",L"   ",L" \u3000\u00a0 "}) {
            verify(SetDlgItemTextW(dialog,102,blank)!=FALSE);
            verify(!IsWindowEnabled(GetDlgItem(dialog,IDOK)));
            SendMessageW(dialog,WM_COMMAND,IDOK,0);
            verify(IsWindowVisible(dialog)!=FALSE);
        }
        verify(SetDlgItemTextW(dialog,102,L"有效名称") && IsWindowEnabled(GetDlgItem(dialog,IDOK)));
        verify(PostMessageW(GetDlgItem(dialog,102),WM_KEYDOWN,VK_ESCAPE,1)!=FALSE);
        wait([&]{return !app.input_.worker.joinable();});
        verify(m.zones.size()==count+1);
        app.ZoneName(firstCustom);
        dialog=shown();
        verify(SetDlgItemTextW(dialog,102,L"取消重命名")!=FALSE);
        verify(PostMessageW(GetDlgItem(dialog,104),BM_CLICK,0,0)!=FALSE);
        wait([&]{return !app.input_.worker.joinable();});
        verify(!IsWindow(dialog) && m.zones.at(firstCustom).title==L"最新分区");
        app.ZoneName();
        finish(shown(),IDCANCEL);
        verify(m.zones.size()==count+1);
        app.Save();
        Model saved;
        verify(saved.Load(app.settings_) && saved.zones.at(firstCustom).title==L"最新分区");
        // 空间不足且重新使用旧编号时，后面的分区可能遮住刚创建的分区。
        m.width=320;m.height=240;
        app.work_={0,0,m.width,m.height};
        verify(m.AddZone(L"保留的分区")==firstCustom+1 && m.RemoveZone(firstCustom));
        app.RenderZones();
        app.ZoneName();
        dialog=shown();
        verify(SetDlgItemTextW(dialog,102,L"新分区")!=FALSE);
        finish(dialog,IDOK);
        verify(m.zones.at(firstCustom).title==L"新分区");
        const auto created=app.zones_.at(firstCustom)->hwnd;
        RECT a{},b{},intersection{};
        verify(GetWindowRect(created,&a) && GetWindowRect(app.zones_.at(firstCustom+1)->hwnd,&b) &&
               IntersectRect(&intersection,&a,&b));
        verify(exposed(created));
        std::puts("hidden startup: zone created, refocused, renamed and cancelled");
    }
    void zoneDrag(int dpi) {
        m.showZones=m.autoZones=true;
        app.settings_=settings.path.wstring();
        app.dpi_=dpi;
        app.work_={0,0,MulDiv(1160,dpi,96),MulDiv(510,dpi,96)};
        m.width=1160;m.height=510;m.dockBottom=578;
        m.desktopReady=true;
        app.palette_.transparent=false;
        verify(app.Create(app.board_,L"Lume.DockCheck.Board",L""));
        for (int i=0;i<8;++i)
            m.files.push_back({std::to_wstring(i),L"样品",i<7?L"文件夹":L"应用"});
        m.Classify();
        const int id=m.AddZone(L"项目");
        const Box start=m.zones.at(id).placement={84,275,320,146};
        app.RenderZones();
        auto& source=*app.zones_.at(id);
        const auto& neighbor=*app.zones_.at(1);
        // 真实客户区的最后一列和最后一行在分数缩放下也必须能抓住边缘。
        RECT client{};
        verify(GetClientRect(source.hwnd,&client)!=FALSE);
        auto checkHit=[&](POINT point,int hit) {
            const auto i=app.IndexAt(source,point);
            verify(i>=0 && source.layout.buttons[i].action==Action::Resize && source.layout.buttons[i].index==hit);
            app.Move(source,point);
            verify(GetCursor()==LoadCursorW(nullptr,ZoneResizeCursor(hit)));
        };
        const int x=client.right-1,y=client.bottom-1,corner=MulDiv(6,dpi,96);
        checkHit({0,y/2},HTLEFT);
        checkHit({x,y/2},HTRIGHT);
        checkHit({x/2,0},HTTOP);
        checkHit({x/2,y},HTBOTTOM);
        checkHit({corner,corner},HTTOPLEFT);
        checkHit({x-corner,corner},HTTOPRIGHT);
        checkHit({corner,y-corner},HTBOTTOMLEFT);
        checkHit({x-corner,y-corner},HTBOTTOMRIGHT);
        verify(app.IndexAt(source,{-1,y/2})<0 && app.IndexAt(source,{x+1,y/2})<0);
        const auto first=neighbor.layout.bounds,second=app.zones_.at(2)->layout.bounds;
        const Box snapped{first.x-start.w-zoneGap,first.y,start.w,start.h};
        auto bounds=[&](const Surface& s,Box expected,std::source_location loc=std::source_location::current()) {
            RECT r{},want=expected.pixels(dpi);
            verify(GetWindowRect(s.hwnd,&r)!=FALSE);
            if (s.layout.bounds!=expected || !EqualRect(&r,&want)) {
                std::fprintf(stderr,"dpi=%d zone=%d, expected=(%ld %ld %ld %ld), actual=(%ld %ld %ld %ld)\n",
                    dpi,s.layout.zone,want.left,want.top,want.right,want.bottom,r.left,r.top,r.right,r.bottom);
                verify(false,loc);
            }
        };
        auto preview=[&](Action what,int dx,int dy) {
            const auto& buttons=source.layout.buttons;
            auto it=std::ranges::find(buttons,what,&Button::action);
            verify(it!=buttons.end());
            app.Press(source,at(it->box,dpi));
            verify(app.drag_.source==&source && app.drag_.button.action==what);
            POINT p=app.drag_.point;
            app.DragMotion({p.x+MulDiv(dx,dpi,96),p.y+MulDiv(dy,dpi,96)});
            verify(app.drag_.snap && app.drag_.moved);
        };
        for (bool cancel:{true,false}) {
            UpdateWindow(neighbor.hwnd);
            preview(Action::Move,snapped.x-start.x+8,snapped.y-start.y+5);
            bounds(source,snapped);
            verify(m.zones.at(id).placement==start);
            if (cancel) SendMessageW(source.hwnd,WM_CANCELMODE,0,0);
            else app.EndDrag();
            verify(!app.drag_.source && !GetCapture() && !m.zones.at(1).placement.w);
            bounds(source,cancel?start:snapped);
            bounds(neighbor,first);
            bounds(*app.zones_.at(2),second);
            verify(!GetUpdateRect(neighbor.hwnd,nullptr,FALSE));
        }
        preview(Action::Resize,6,first.h-snapped.h-5);
        const Box aligned{snapped.x,snapped.y,snapped.w,first.h};
        bounds(source,aligned);
        app.EndDrag();
        bounds(source,aligned);
        bounds(neighbor,first);
        app.Save();
        Model restored;
        verify(restored.Load(app.settings_) && restored.zones.at(id).placement==aligned);
    }
    void screenEdges() {
        enumerate(m);
        verify(!m.displays.empty());
        app.settings_=settings.path.wstring();
        app.animations_=true;
        verify(app.Create(app.board_,L"Lume.DockCheck.Board",L""));
        verify(app.Create(app.rail_,L"Lume.DockCheck.Rail",L""));
        app.dpi_=GetDpiForWindow(app.board_.hwnd);
        std::vector<WindowItem> items;
        for (auto screen:m.displays) {
            const auto index=static_cast<int>(items.size());
            const auto& r=m.stageDisplays.emplace_back(StageDisplay::Describe(screen,index)).bounds;
            if (!index) app.work_=r;
            auto& w=items.emplace_back();
            w.monitor=screen;
            w.appName=L"台前调度测试 "+std::to_wstring(index);
            w.exePath=L"C:\\Demo\\Edge"+std::to_wstring(index)+L".exe";
            w.handle=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",w.appName.c_str(),WS_POPUP,
                (r.left+r.right)/2-200,(r.top+r.bottom)/2-120,400,240,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
            verify(w.handle!=nullptr);
            GetWindowThreadProcessId(w.handle,&w.processId);
            ShowWindow(w.handle,SW_SHOWNOACTIVATE);
        }
        m.SetWindows(items);
        // 关闭时陈旧的显示请求、边缘感应、快捷键均不可显示侧栏。
        app.CreateRails();
        app.RenderRail(app.rail_,true);
        app.Dispatch(app.board_,openRail,0,0);
        app.Dispatch(app.board_,WM_HOTKEY,2,0);
        app.AutoRails();
        verify(!app.AnyRail() && !IsWindowVisible(app.rail_.hwnd) && !app.rail_.strip.Overlay());
        m.stageMode=true;
        app.stage_.SetEnabled(true);
        app.CreateRails();
        app.EachRail([&](Surface& s) {
            s.strip.pinned=false;
            app.RenderRail(s,true);
        });
        const auto host=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",L"",WS_POPUP,
            0,0,136,39,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        verify(host!=nullptr);
        for (size_t i=0;i<items.size();++i) {
            auto* rail=app.RailFor(items[i].monitor);
            verify(rail!=nullptr);
            auto& s=*rail;
            for (auto side:{StageSide::Auto,StageSide::Left,StageSide::Right}) {
                m.SetStagePosition(i,side);
                app.RenderRail(s,true);
                const bool right=m.StageOnRight(i);
                const auto& band=s.band.bounds;
                RECT edge{};
                verify(s.layout.collapsed && s.layout.count==1 && !s.strip.Count());
                verify(IsWindowVisible(s.strip.Overlay()) && GetWindowRect(s.hwnd,&edge));
                verify(right?edge.right==band.right:edge.left==band.left);
                const POINT p{right?edge.right-1:edge.left,(edge.top+edge.bottom)/2};
                // 系统托盘菜单的隐藏宿主可能长时间持有前台。此时以本屏实际可见窗口判断遮挡。
                const auto x=right?band.right-136:band.left;
                verify(SetWindowPos(host,nullptr,x,p.y,136,39,SWP_NOACTIVATE|SWP_NOZORDER)!=FALSE);
                verify(!app.OverlapsStage(s,host));
                ShowWindow(host,SW_SHOWNOACTIVATE);
                verify(app.OverlapsStage(s,host));
                ShowWindow(host,SW_HIDE);
                auto& front=m.windows[i];
                front.stillOnStage=true;
                RECT original{};
                verify(GetWindowRect(front.handle,&original)!=FALSE);
                const UINT flags=SWP_NOACTIVATE|SWP_NOZORDER|SWP_NOSIZE;
                verify(SetWindowPos(front.handle,nullptr,right?band.right-400:band.left,p.y,0,0,flags)!=FALSE);
                verify(app.OverlapsStage(s,host));
                // 屏幕中央出现临时弹窗时，仍按底下主窗口的范围判断侧栏遮挡。
                verify(SetWindowPos(host,nullptr,(band.left+band.right)/2,p.y,0,0,flags|SWP_SHOWWINDOW)!=FALSE);
                verify(app.OverlapsStage(s,host));
                ShowWindow(host,SW_HIDE);
                verify(SetWindowPos(front.handle,nullptr,original.left,original.top,0,0,flags)!=FALSE);
                front.stillOnStage=false;
                verify(WindowFromPoint(p)==s.hwnd);
                verify(WindowFromPoint({p.x,edge.top+1})==s.hwnd);
                const LONG inward=right?-1:1;
                app.RevealEdge(s,{p.x-inward,p.y});
                app.RevealEdge(s,{p.x+inward*MulDiv(32,s.band.dpi,96),p.y});
                verify(!app.AnyRail());
                const auto expected=app.CardFor(items[i],nullptr);
                app.RevealEdge(s,{p.x+inward*MulDiv(12,s.band.dpi,96),p.y});
                verify(s.strip.open && s.strip.slide.duration && !s.layout.collapsed);
                app.EachRail([&](Surface& other){verify(&s==&other || other.layout.collapsed);});
                const auto start=s.strip.slide.began;
                app.MoveRail(s,start+std::chrono::milliseconds(60));
                RECT partial{};
                verify(GetWindowRect(s.hwnd,&partial)!=FALSE);
                verify(right?partial.left<p.x && partial.right>band.right:partial.left<band.left && partial.right>p.x);
                s.strip.slide.began-=std::chrono::seconds(1);
                app.Frame();
                const auto shown=s.strip.Origin(items[i].handle);
                verify(!IsRectEmpty(&shown) && EqualRect(&expected,&shown));
                verify(WindowFromPoint({(shown.left+shown.right)/2,(shown.top+shown.bottom)/2})==s.hwnd);
                app.ArmRail(s,false);
                s.strip.slide.began-=std::chrono::seconds(1);
                app.Frame();
                verify(s.layout.collapsed && !s.strip.Count() && WindowFromPoint(p)==s.hwnd);
                std::printf("monitor=%zu dpi=%d %s edge=%ld width=%ld\n",i,s.band.dpi,right?"right":"left",p.x,edge.right-edge.left);
            }
        }
        // 同应用的每个独立窗口都可以直接命中。关闭一扇后其他卡片仍指向原窗口。
        auto& rail=app.rail_;
        auto sibling=items.front(),other=sibling;
        sibling.handle=host;
        other.handle=app.board_.hwnd;
        other.exePath=L"other.exe";
        app.animations_=false;
        rail.strip.open=true;
        m.SetWindows({items.front(),sibling,other});
        app.RenderRail(rail,true);
        auto checkCards=[&](int count) {
            verify(rail.layout.count==count);
            for (const auto& b:rail.layout.buttons) {
                const auto rect=rail.strip.Origin(m.windows[b.index].handle);
                POINT cursor{(rect.left+rect.right)/2,(rect.top+rect.bottom)/2};
                verify(!IsRectEmpty(&rect) && ScreenToClient(rail.hwnd,&cursor));
                const int row=app.IndexAt(rail,cursor);
                verify(row>=0 && rail.layout.buttons[row].index==b.index);
            }
        };
        checkCards(3);
        // 侧栏右键也有按下与松开两步。菜单取消、捕获移交、移出或隐藏之后，
        // 不能开出上次窗口的菜单，也不能改变程序坞的按下状态或阻塞顶栏刷新。
        const auto preview=rail.strip.Origin(items.front().handle);
        POINT point{(preview.left+preview.right)/2,(preview.top+preview.bottom)/2};
        verify(ScreenToClient(rail.hwnd,&point)!=FALSE);
        const auto atCard=MAKELPARAM(point.x,point.y);
        for (auto message:{WM_CANCELMODE,WM_CAPTURECHANGED,WM_MOUSELEAVE,WM_SHOWWINDOW}) {
            app.dockBackgroundPressed_=true;
            app.Dispatch(rail,WM_RBUTTONDOWN,MK_RBUTTON,atCard);
            verify(app.rightPress_.surface==&rail && app.rightPress_.card.window==items.front().handle);
            app.Dispatch(rail,message,0,0);
            verify(!app.rightPress_.surface && !app.rightPress_.card.window && app.dockBackgroundPressed_);
            app.Dispatch(rail,WM_RBUTTONUP,0,atCard);
        }
        app.dockBackgroundPressed_=false;
        app.Dispatch(rail,WM_RBUTTONDOWN,MK_RBUTTON,atCard);
        m.battery={};
        app.UpdateBattery({74,true});
        verify(m.battery.Visible() && !app.pendingBattery_);
        app.Dispatch(rail,WM_CANCELMODE,0,0);
        DestroyWindow(host);
        m.SetWindows({items.front(),other});
        app.RenderRail(rail,true);
        checkCards(2);
        rail.strip.pinned=false;
        app.desktopRevealed_=true;
        app.AutoRails();
        app.RailTimer(rail,App::RailLeave);
        verify(rail.strip.open && !rail.strip.pinned);
        app.desktopRevealed_=false;
        m.SetWindows({});
        app.EachRail([&](Surface& s) {
            app.RenderRail(s,true);
            verify(!IsWindowVisible(s.hwnd) && !s.strip.Overlay());
        });
        for (const auto& w:items) DestroyWindow(w.handle);
    }
    void workers() {
        struct Busy {
            Busy()=default;
            Busy(Busy&&) {throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));}
            void operator()() const {}
        };
        std::thread worker;
        verify(!App::StartWorker(worker,Busy{}) && !worker.joinable());
        int result{};
        verify(App::StartWorker(worker,[&]{result=1;}));
        const auto replaced=App::StartWorker(worker,[&]{result=2;});
        worker.join();
        verify(!replaced && result==1);
    }
    void startupScan() {
        app.settings_=settings.path.wstring();
        app.started_=Clock::now();
        m.showMenuBar=m.showDock=m.hideTaskbar=m.stageMode=false;
        m.showZones=app.watchingFiles_=true;
        verify(app.Create(app.board_,L"Lume.DockCheck.Board",L""));
        const auto board=app.board_.hwnd;
        for (unsigned attempt=1;attempt<=3;++attempt) {
            app.desktopDirty_=false;
            app.DesktopScanFailed();
            verify(m.showZones && app.watchingFiles_ && !m.desktopReady && !app.shell_.IconsHidden() &&
                   app.desktopDirty_ && app.startupScanRetries_==attempt);
            if (attempt<3) verify(KillTimer(board,App::FileRefresh)!=FALSE);
        }
        // 用户在等待中关闭分区，晚到的定时器也不能接管桌面。
        m.showZones=false;
        app.SyncDesktop();
        app.Timer(App::FileRefresh);
        verify(!app.desktopDirty_ && !app.scans_ && !KillTimer(board,App::FileRefresh));
        m.showZones=app.watchingFiles_=true;
        app.DesktopScanFailed();
        verify(!m.showZones && !app.watchingFiles_ && !app.shell_.IconsHidden() &&
               !KillTimer(board,App::FileRefresh));
        verify(!app.dirty_ && m.Preferred(&Model::showZones));
        app.Changed(false);
        app.Save();
        Model saved;
        verify(saved.Load(app.settings_) && saved.showZones);
        app.startupScanRetries_=0;
        m.showZones=app.watchingFiles_=m.desktopReady=true;
        app.DesktopScanFailed();
        verify(!m.showZones && !app.startupScanRetries_);
    }
    void shellRetries() {
        app.settings_=settings.path.wstring();
        app.work_={0,0,980,740};
        app.palette_.transparent=false;
        verify(app.Create(app.board_,L"Lume.DockCheck.Board",L""));
        const auto board=app.board_.hwnd;
        m.showMenuBar=m.showDock=m.hideTaskbar=false;
        m.showZones=m.desktopReady=app.watchingFiles_=true;
        auto& file=m.files.emplace_back();
        file.path=L"C:\\test.txt";
        file.name=L"test.txt";
        file.category=L"文档";
        m.Classify();
        app.RenderZones();
        verify(m.showZones && app.zoneRetry_.pending && app.zoneRetry_.attempts==1 && !app.shell_.IconsHidden());
        for (int i=0;i<6;++i) app.RenderZones();
        verify(m.showZones && app.zoneRetry_.attempts==1 && KillTimer(board,App::ZoneIconsRetry));

        // 私有宿主稍后就绪，列表原已隐藏，确认无需启动额外保护进程。
        auto create=[&](LPCWSTR name,HWND parent) {
            WNDCLASSW wc{};
            wc.hInstance=GetModuleHandleW(nullptr);
            wc.lpszClassName=name;
            wc.lpfnWndProc=DefWindowProcW;
            verify(RegisterClassW(&wc) || GetLastError()==ERROR_CLASS_ALREADY_EXISTS);
            const auto window=CreateWindowExW(0,name,L"",parent?WS_CHILD:WS_POPUP,0,0,32,32,parent,nullptr,wc.hInstance,nullptr);
            verify(window!=nullptr);
            return window;
        };
        const auto view=create(L"SHELLDLL_DefView",board);
        const auto icons=create(L"SysListView32",view);
        fixture::host=board;
        app.Timer(App::ZoneIconsRetry);
        verify(m.showZones && app.shell_.IconsHidden() && !app.zoneRetry_.attempts && !app.zoneRetry_.pending);
        fixture::host=nullptr;
        DestroyWindow(icons);
        DestroyWindow(view);
        app.RenderZones();
        verify(app.zoneRetry_.pending);
        m.SetPreference(&Model::showZones,false);
        app.SyncDesktop();
        app.Timer(App::ZoneIconsRetry);
        verify(!m.showZones && !app.zoneRetry_.attempts && !KillTimer(board,App::ZoneIconsRetry));
        m.SetPreference(&Model::showZones,true);
        app.watchingFiles_=m.desktopReady=true;
        app.RenderZones();
        for (unsigned attempt=1;attempt<=4;++attempt) {
            verify(m.showZones && app.zoneRetry_.attempts==attempt && app.zoneRetry_.pending);
            app.Timer(App::ZoneIconsRetry);
        }
        verify(!m.showZones && !app.zoneRetry_.pending && !app.watchingFiles_ && !app.dirty_);

        // 句柄已存在而外壳尚不可用时同样等待。成功后再次失败应获得完整重试次数。
        const auto bar=create(L"Shell_TrayWnd",nullptr);
        m.showDock=m.hideTaskbar=true;
        app.ApplyVisibility();
        verify(app.taskbarRetry_.pending && m.hideTaskbar && !m.systemHidden);
        fixture::host=board;
        app.ApplyVisibility();
        verify(m.systemHidden && !app.taskbarRetry_.attempts && !KillTimer(board,App::TaskbarRetry));
        fixture::host=nullptr;
        app.ApplyVisibility();
        for (unsigned attempt=1;attempt<=4;++attempt) {
            verify(m.hideTaskbar && app.taskbarRetry_.pending && app.taskbarRetry_.attempts==attempt);
            app.Timer(App::TaskbarRetry);
        }
        DestroyWindow(bar);
        verify(!m.hideTaskbar && !app.taskbarRetry_.pending && !app.dirty_);
        m.dockZoom=150;
        app.Changed(false);
        app.Save();
        Model saved;
        verify(saved.Load(app.settings_) && saved.showZones && saved.hideTaskbar && saved.dockZoom==150);
    }
    void startupChecks() {
        // 独立桌面没有外壳，在所有占位关闭的情况下重放启动中断和收窗失败。
        app.settings_=settings.path.wstring();
        app.started_=Clock::now();
        m.showMenuBar=m.showDock=m.showZones=m.hideTaskbar=m.stageMode=false;
        verify(app.Create(app.board_,L"Lume.DockCheck.Board",L""));
        verify(app.Create(app.rail_,L"Lume.DockCheck.Rail",L""));
        verify(app.Create(dock,L"Lume.DockCheck.Dock",L""));
        verify(app.Create(app.bar_,L"Lume.DockCheck.Bar",L""));
        app.preparing_=App::Preparing::Area;
        app.preparingSince_=GetTickCount();
        app.Render();
        app.Dispatch(app.board_,WM_HOTKEY,1,0);
        app.Dispatch(app.board_,WM_HOTKEY,2,0);
        app.RefreshWindows();
        verify(!app.snapshots_ && !app.renders_ && !app.active_ && !app.watchingFiles_ && !app.AnyRail());
        app.Dispatch(app.board_,WM_DISPLAYCHANGE,0,0);
        verify(app.startupAreaChanged_);
        app.Timer(App::StartupCheck);
        verify(!app.startupAreaChanged_ && app.startupResets_==1 && app.areas_==1 &&
               app.preparing_==App::Preparing::Area && !app.renders_);
        app.preparing_=App::Preparing::Windows;
        m.stageMode=true;
        app.stage_.SetEnabled(true);
        app.startupParks_.unconfirmed=1;
        app.Timer(App::StartupCheck);
        verify(!app.stage_.Enabled() && !m.stageMode && app.areas_==2 && !app.renders_ &&
               app.preparing_==App::Preparing::Area && app.launch_==App::Startup::Settings);
        verify(!app.dirty_ && m.Preferred(&Model::stageMode));
        app.Timer(App::StartupCheck);
        verify(app.preparing_==App::Preparing::Ready && app.renders_ && !app.active_ &&
               !IsWindowVisible(app.board_.hwnd) && !IsWindowVisible(app.bar_.hwnd) &&
               !IsWindowVisible(dock.hwnd) && !app.AnyRail() && !app.scans_);
        app.QueueRefresh();
        const auto due=app.refreshDue_;
        app.QueueRefresh(true);
        const auto early=app.refreshDue_;
        for (int i=0;i<64;++i) app.QueueRefresh(i%2==0);
        verify(app.refreshQueued_ && early<=due && app.refreshDue_==early);
        app.Timer(App::WindowsRefresh);
        verify(!app.refreshQueued_);
        m.showMenuBar=true;
        for (int i=0;i<64;++i) app.ScheduleTray();
        verify(app.trayScheduled_);
        app.Timer(App::TrayRefresh);
        verify(!app.trayScheduled_ && app.trayReloads_==1);
        m.showMenuBar=false;
        // 不注册应用栏，用独立桌面上没有实际占位的显示器模拟升级后丢失边界。
        m.stageMode=true;
        app.stage_.SetEnabled(true);
        const auto samples=app.snapshots_;
        for (int i=0;i<5;++i) app.Timer(App::TrayFocusCheck);
        verify(app.snapshots_==samples+3 && app.trayFocusPass_==3);
        m.stageDisplays={{nullptr,1,L"主屏"},{nullptr,2,L"副屏"}};
        verify(m.ToggleReserve(1));
        app.rail_.strip.pinned=true;
        verify(app.ReadReservations(false) && m.Reservation(0)==ReservationState::Checking);
        const auto areas=app.areas_;
        app.Timer(App::StartupWindowCheck);
        verify(m.Reservation(0)==ReservationState::Unavailable && m.ReserveStage(0));
        verify(m.Reservation(1)==ReservationState::Normal && !m.ReserveStage(1));
        app.Timer(App::StartupSideCheck);
        verify(!app.dirty_ && app.areas_==areas && !m.showDock && !m.showMenuBar);
        for (int i=0;i<8;++i) app.Timer(App::StartupSideCheck);
        verify(app.startupSidePass_==3 && app.areas_==areas);
        app.rail_.strip.pinned=false;
        verify(app.ReadReservations(true) && m.Reservation(0)==ReservationState::Collapsed);
        m.stageMode=false;
        app.stage_.SetEnabled(false);
        verify(app.ReadReservations(true) && m.reservations.empty() && m.ReserveStage(0));
        app.closing_=true;
        app.ReleaseShell();
        app.ReleaseShell();
        app.Render();
        verify(!app.active_ && !app.stage_.Enabled() && !app.watchingFiles_);
    }
    void firstOpen() {
        // 在任何面板调用显示函数前，验证静默启动后的第一次显式设置请求。
        app.work_={0,0,980,740};
        app.logo_=LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1));
        verify(app.Create(app.board_,L"Lume.DockCheck.Board",L""));
        verify(!app.settingsWindow_ && (GetWindowLongPtrW(app.board_.hwnd,GWL_EXSTYLE)&WS_EX_TOOLWINDOW));
        m.width=980;
        m.height=740;
        m.showZones=m.desktopReady=true;
        const int id=m.AddZone(L"右上角");
        m.zones.at(id).placement={520,140,420,320};
        app.desktopFront_=true;
        app.Render();
        const HWND zone=app.zones_.at(id)->hwnd;
        verify(IsWindowVisible(zone) && (GetWindowLongPtrW(zone,GWL_EXSTYLE)&WS_EX_TOPMOST));
        verify(app.windows_.Snapshot().empty());
        app.Dispatch(app.board_,openSettings,0,0);
        const HWND h=app.settingsWindow_;
        verify(h && IsWindowVisible(h) && !IsIconic(h) && IsSettingsWindow(h));
        auto checkOrder=[&] {
            RECT frame{},area{},overlap{};
            verify(GetWindowRect(h,&frame) && GetWindowRect(zone,&area) && IntersectRect(&overlap,&frame,&area));
            verify(!(GetWindowLongPtrW(h,GWL_EXSTYLE)&WS_EX_TOPMOST) &&
                   !(GetWindowLongPtrW(zone,GWL_EXSTYLE)&WS_EX_TOPMOST) && !app.zonesFront_);
            verify(WindowFromPoint({(overlap.left+overlap.right)/2,(overlap.top+overlap.bottom)/2})==h);
        };
        checkOrder();
        verify(app.refreshQueued_);
        app.Timer(App::WindowsRefresh);
        verify(m.windows.size()==1 && m.windows[0].handle==h && m.windows[0].isSettings &&
               m.windows[0].icon && !m.windows[0].genericIcon && m.windows[0].exePath.empty());
        verify(m.DockCount()==1 && m.DockWindow(0)==0 && !m.CanPin(0));
        const auto layout=m.Dock();
        const auto rows=menu::TaskRows(m,item(layout,0),m.windows.front());
        using C=menu::Command;
        auto has=[&](C command){return std::ranges::count(rows,command,&menu::Entry::command);};
        verify(has(C::CloseWindow) && has(C::Minimize) && !has(C::EndTask) && !has(C::Launch) && !has(C::Pin));
        ShowWindow(h,SW_SHOWMINNOACTIVE);
        verify(IsIconic(h)!=FALSE && app.refreshQueued_);
        app.Timer(App::WindowsRefresh);
        verify(m.minimized==std::vector<int>{0} && !m.DockCount() && m.Dock().count==1);
        app.desktopFront_=true;
        app.Render();
        verify(app.zonesFront_);
        app.Fire(app.bar_,m.MenuBar().buttons.front());
        verify(h==app.settingsWindow_ && IsWindowVisible(h) && !IsIconic(h));
        UpdateWindow(h);
        checkOrder();
        app.Timer(App::WindowsRefresh);
        verify(m.minimized.empty() && m.DockCount()==1 && app.windows_.Snapshot().size()==1);
        // 程序坞手动还原及侧栏归还均须复用同一个设置窗口。
        for (bool parked:{false,true}) {
            ShowWindow(h,SW_SHOWMINNOACTIVE);
            app.Timer(App::WindowsRefresh);
            auto items=m.windows;
            items[0].stageParked=parked;
            m.SetWindows(std::move(items));
            m.stageMode=true;
            const auto before=m.Rail(true,m.windows.front().monitor,740);
            m.stageMode=false;
            verify(parked ? (before.count==1 && before.buttons[0].index==0 && m.minimized.empty()) :
                            (!before.count && m.minimized==std::vector<int>{0}));
            app.desktopFront_=true;
            app.Render();
            app.SwitchTo(parked?app.rail_:app.dock_,0,{},false,true);
            verify(h==app.settingsWindow_ && !IsIconic(h));
            checkOrder();
            app.Timer(App::WindowsRefresh);
            verify(m.windows.size()==1 && m.DockCount()==1);
        }
        verify(menu::CloseTask(m.windows.front()));
        MSG close{};
        verify(PeekMessageW(&close,h,WM_CLOSE,WM_CLOSE,PM_REMOVE));
        DispatchMessageW(&close);
        verify(!app.settingsWindow_ && !app.preferences_ && !IsWindow(h) && app.refreshQueued_);
        app.Timer(App::WindowsRefresh);
        verify(m.windows.empty() && !m.DockCount() && m.minimized.empty() && IsWindowVisible(zone));
        // 从管理工具栏打开时，同样先退回桌面层。在独立桌面用现有快照，不启动文件扫描。
        app.watchingFiles_=app.active_=true;
        app.Render();
        verify(IsWindowVisible(app.board_.hwnd) && m.overlay && IsWindowVisible(zone));
        app.Fire(app.bar_,m.MenuBar().buttons.front());
        const auto reopened=app.settingsWindow_;
        verify(IsSettingsWindow(reopened) && !app.active_ && !m.overlay && !IsWindowVisible(app.board_.hwnd));
        verify(!(GetWindowLongPtrW(zone,GWL_EXSTYLE)&WS_EX_TOPMOST) && !app.scans_);
        ShowWindow(reopened,SW_SHOWMINNOACTIVE);
        app.closing_=true;
        app.ReleaseShell();
        verify(!app.settingsWindow_ && !app.preferences_ && !IsWindow(reopened));
        std::puts("settings: desktop/board order, single dock entry, minimize, restore, close and shutdown verified");
    }
    void setup(int dpi) {
        m.showZones=m.stageMode=false;
        wchar_t path[2049]{};
        verify(GetModuleFileNameW(nullptr,path,2049)>0);
        self=path;
        app.settings_=settings.path.wstring();
        app.dpi_=dpi;
        app.work_={0,0,MulDiv(960,dpi,96),MulDiv(480,dpi,96)};
        app.dockBounds_=app.work_;
        app.dockBounds_.top=app.dockBounds_.bottom-MulDiv(68,dpi,96);
        m.width=960;
        m.height=480;
        app.animations_=true;
        app.palette_.transparent=false;
        verify(app.Create(app.board_,L"Lume.DockCheck.Board",L""));
        verify(app.Create(dock,L"Lume.DockCheck.Dock",L""));
        verify(app.Create(app.bar_,L"Lume.DockCheck.Bar",L""));
        std::vector<WindowItem> windows;
        for (int i=0;i<4;++i) {
            auto& w=windows.emplace_back();
            w.handle=reinterpret_cast<HWND>(static_cast<UINT_PTR>(i+1));
            w.processId=i+1;
            w.appName=L"示例 "+std::to_wstring(i);
            w.exePath=i==2?self:L"C:\\Demo\\Demo"+std::to_wstring(i)+L".exe";
            w.icon=LoadIconW(nullptr,i==2?IDI_INFORMATION:IDI_APPLICATION);
        }
        m.SetWindows(windows);
        app.PlaceDock(dock,m.Dock(),true);
        verify(IsWindowVisible(dock.hwnd) && !app.presentFailures_ && m.DockCount()==4);
        RECT previous{};
        for (auto* part:{&app.leftEdge_,&dock,&app.rightEdge_}) {
            RECT r{};
            verify(IsWindowVisible(part->hwnd) && GetWindowRect(part->hwnd,&r));
            verify(r.left==previous.right && r.right>r.left);
            previous=r;
            if (part==&dock) continue;
            verify(r.top==app.dockBounds_.top && r.bottom==app.dockBounds_.bottom);
            verify(part->layout.buttons[0].action==Action::ShowDesktop);
            verify(!(GetWindowLongPtrW(part->hwnd,GWL_EXSTYLE)&WS_EX_TOPMOST));
            BYTE alpha{};
            app.SetHot(*part,0);
            verify(GetLayeredWindowAttributes(part->hwnd,nullptr,&alpha,nullptr) && alpha==1);
            app.SetHot(*part,-1);
            verify(GetLayeredWindowAttributes(part->hwnd,nullptr,&alpha,nullptr) && alpha==1);
        }
        verify(previous.right==app.dockBounds_.right);
        app.HideDock(dock);
        verify(!IsWindowVisible(app.leftEdge_.hwnd) && !IsWindowVisible(app.rightEdge_.hwnd));
        app.PlaceDock(dock,m.Dock(),true);
    }
    void statusArea(int dpi) {
        setup(dpi);
        auto& bar=app.bar_;
        m.dockBottom=480;
        m.height=412;
        app.work_.bottom=app.dockBounds_.top;
        m.barHeight=0;
        app.SuspendBar(false);
        verify(m.StatusAtDock() && app.statusLocation_==App::StatusLocation::Bottom);
        app.UpdateBattery({72,true,true});
        app.Render(true);
        for (auto style:{DockStyle::Frosted,DockStyle::Opaque,DockStyle::Transparent}) {
            m.dockStyle=style;
            app.Render(true);
            RECT area{},edge{},base{};
            verify(IsWindowVisible(bar.hwnd) && IsWindowVisible(dock.hwnd));
            verify(GetWindowRect(bar.hwnd,&area) && GetWindowRect(app.rightEdge_.hwnd,&edge));
            verify(GetWindowRect(dock.hwnd,&base) && base.right<=area.left && edge.right<=area.left);
            verify(area.top>=app.dockBounds_.top && area.bottom<=app.dockBounds_.bottom &&
                   area.right<=app.dockBounds_.right && area.right>=app.dockBounds_.right-MulDiv(11,dpi,96));
            for (const auto& button:bar.layout.buttons) {
                auto point=at(button.box,dpi);
                verify(app.IndexAt(bar,point)==&button-bar.layout.buttons.data());
                verify(ClientToScreen(bar.hwnd,&point) && WindowFromPoint(point)==bar.hwnd);
            }
            auto zoom=m.Dock(1.,double(dock.layout.buttons.size()-1));
            verify(zoom.bounds.pixels(dpi).right<area.left);
        }
        app.HideDock(dock);
        verify(!IsWindowVisible(bar.hwnd) && !IsWindowVisible(app.rightEdge_.hwnd));
        app.Render(true);
        verify(IsWindowVisible(bar.hwnd));
        app.UpdateBattery({});
        verify(bar.layout==m.MenuBar() && dock.layout==m.Dock());
        const auto right=bar.layout.bounds.x;
        app.UpdateBattery({100,true});
        verify(bar.layout.bounds.x<right && dock.layout==m.Dock());
        m.SetPreference(&Model::showMenuBar,true);
        app.SyncBarRunning(false);
        verify(!IsWindowVisible(bar.hwnd) && app.statusLocation_==App::StatusLocation::Top);
        m.barHeight=28;
        app.menuBounds_={0,0,app.work_.right,MulDiv(28,dpi,96)};
        app.Render(true);
        RECT top{};
        verify(IsWindowVisible(bar.hwnd) && GetWindowRect(bar.hwnd,&top) && EqualRect(&top,&app.menuBounds_));
        verify(m.DockWidth()==m.width);
        app.SuspendBar(false);
        app.SuspendBar(true);
        verify(app.statusLocation_==App::StatusLocation::Hidden && !m.HasStatus() && !IsWindowVisible(bar.hwnd));
    }
    void floatingToolbar() {
        setup(96);
        RECT rightEdge{},leftEdge{};
        verify(GetWindowRect(app.rightEdge_.hwnd,&rightEdge) && GetWindowRect(app.leftEdge_.hwnd,&leftEdge));
        verify(rightEdge.right-rightEdge.left>=40 && leftEdge.right-leftEdge.left>=40);
        // 模拟飞书录屏悬浮条（右下角置顶工具栏）和拖入底栏空白区的普通窗口。
        const int barW=std::min<int>(32,int(rightEdge.right-rightEdge.left)/2);
        const int barH=std::max<int>(16,int(rightEdge.bottom-rightEdge.top)-8);
        HWND recorder=CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",L"Recorder",
            WS_POPUP|WS_VISIBLE|SS_NOTIFY,rightEdge.right-barW,rightEdge.top+4,barW,barH,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        HWND normal=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",L"Normal",
            WS_POPUP|WS_VISIBLE|SS_NOTIFY,leftEdge.left+4,leftEdge.top+4,24,barH,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        verify(recorder && normal);
        auto cleanup=[&]{DestroyWindow(normal);DestroyWindow(recorder);};
        try {
            // 强制刷新程序坞布局和两侧热区后，置顶录屏条与普通窗口仍必须优先命中，不能被透明热区遮挡。
            app.PlaceDock(dock,m.Dock(),true);
            app.DockEdges(true);
            const POINT onRecorder{rightEdge.right-barW/2,rightEdge.top+4+barH/2};
            const POINT onEmptyRight{rightEdge.left+4,rightEdge.top+4+barH/2};
            const POINT onNormal{leftEdge.left+16,leftEdge.top+4+barH/2};
            verify(WindowFromPoint(onRecorder)==recorder);
            verify(WindowFromPoint(onEmptyRight)==app.rightEdge_.hwnd);
            verify(WindowFromPoint(onNormal)==normal);
            // 已置顶的程序坞和状态栏在强制刷新时不应把自身重新抬到其他置顶悬浮条之上。
            RECT dockRect{};
            verify(GetWindowRect(dock.hwnd,&dockRect));
            verify(SetWindowPos(recorder,HWND_TOPMOST,dockRect.left+16,dockRect.top+8,32,24,SWP_NOACTIVATE|SWP_SHOWWINDOW));
            app.PlaceDock(dock,m.Dock(),true);
            const POINT overDock{dockRect.left+32,dockRect.top+20};
            verify(WindowFromPoint(overDock)==recorder);

            auto& bar=app.bar_;
            m.dockBottom=480;
            m.height=412;
            app.work_.bottom=app.dockBounds_.top;
            m.barHeight=0;
            app.SuspendBar(false);
            app.Render(true);
            RECT statusRect{};
            verify(IsWindowVisible(bar.hwnd) && GetWindowRect(bar.hwnd,&statusRect));
            verify(SetWindowPos(recorder,HWND_TOPMOST,statusRect.left+8,statusRect.top+4,24,24,SWP_NOACTIVATE|SWP_SHOWWINDOW));
            app.Position(bar,m.MenuBar(),true);
            const POINT overStatus{statusRect.left+20,statusRect.top+16};
            verify(WindowFromPoint(overStatus)==recorder);
        } catch (...) {
            cleanup();
            throw;
        }
        cleanup();
    }
    void missionButton() {
        setup(120);
        m.showMenuBar=false;
        app.space_=app.windows_.CurrentDesktop();
        enumerate(m);
        verify(!m.displays.empty() && !m.stageMode && !app.stage_.Enabled());
        auto hit=[&] {
            const auto& list=dock.layout.buttons;
            const auto it=std::ranges::find(list,Action::Mission,&Button::action);
            verify(it!=list.end() && it->dockSlot<0 && it->icon.w>0);
            auto p=at(it->icon,app.dpi_);
            return MAKELPARAM(p.x,p.y);
        };
        const auto otherPoint=at(dock.layout.buttons[1].icon,app.dpi_);
        const auto start=MAKELPARAM(otherPoint.x,otherPoint.y);
        app.Dispatch(dock,WM_RBUTTONDOWN,MK_RBUTTON,start);
        app.Dispatch(dock,WM_RBUTTONUP,0,hit());
        app.Dispatch(dock,WM_RBUTTONDOWN,MK_RBUTTON,hit());
        app.Dispatch(dock,WM_CANCELMODE,0,0);
        app.Dispatch(dock,WM_RBUTTONUP,0,hit());
        verify(!app.settingsWindow_ && !app.mission_.Active());
        using Page=SettingsView::Page;
        using Opt=SettingsView::Option;
        app.OpenSettings(Page::Mission);
        const auto settingsWindow=app.settingsWindow_;
        verify(settingsWindow && app.preferences_ && app.preferences_->page==Page::Mission && !app.mission_.Active());
        auto& view=*app.preferences_;
        auto press=[&](int index) {
            auto it=std::ranges::find_if(view.rows,[&](const auto& row){return row.option==Opt::MissionKey && row.index==index;});
            verify(it!=view.rows.end());
            view.Focus(int(it-view.rows.begin()));
            const auto p=at({it->area.x,it->area.y-view.scroll,it->area.w,it->area.h},GetDpiForWindow(settingsWindow));
            const auto pos=MAKELPARAM(p.x,p.y);
            SendMessageW(settingsWindow,WM_LBUTTONDOWN,MK_LBUTTON,pos);
            SendMessageW(settingsWindow,WM_LBUTTONUP,0,pos);
            verify(view.recording==index);
        };
        const auto set=[&](UINT vk){SendMessageW(settingsWindow,WM_KEYDOWN,vk,0);};
        press(0);
        set('K');
        verify(view.recording==0 && !view.keyError.empty() && m.missionKeys==defaultMissionKeys);
        set(VK_ESCAPE);
        verify(view.recording<0 && app.settingsWindow_==settingsWindow);
        press(0);
        app.RecordMissionKey({MOD_ALT,VK_F4});
        verify(view.recording==0 && !view.keyError.empty() && m.missionKeys==defaultMissionKeys);
        app.RecordMissionKey({MOD_CONTROL|MOD_ALT,'D'});
        verify(view.recording==0 && !view.keyError.empty() && m.missionKeys==defaultMissionKeys);
        set(VK_F20);
        verify(view.recording<0 && m.missionKeys[0].key==VK_F20 && !view.keyUnavailable[0]);
        const auto old=app.missionHotkeys_[0];
        verify(old && RegisterHotKey(settingsWindow,101,MOD_NOREPEAT,VK_F22));
        press(0);
        set(VK_F22);
        verify(view.recording==0 && !view.keyError.empty() && old==app.missionHotkeys_[0] &&
               m.missionKeys[0].key==VK_F20 && !view.keyUnavailable[0]);
        verify(UnregisterHotKey(settingsWindow,101)!=FALSE);
        set(VK_F22);
        verify(view.recording<0 && app.missionHotkeys_[0]!=old && m.missionKeys[0].key==VK_F22);
        press(1);
        set(VK_F22);
        verify(view.recording==1 && !view.keyError.empty() && !app.missionHotkeys_[1]);
        set(VK_BACK);
        verify(!m.missionKeys[1].key && !app.missionHotkeys_[1]);
        press(1);
        set(VK_F23);
        verify(m.missionKeys[1].key==VK_F23 && app.missionHotkeys_[1] && view.recording<0);
        app.Save();
        Model copy;
        verify(copy.Load(app.settings_) && m.missionKeys==copy.missionKeys);
        app.Timer(App::WindowsRefresh);
        auto hotkey=[&](int i) {
            const auto key=m.missionKeys[i];
            app.Dispatch(app.board_,WM_HOTKEY,app.missionHotkeys_[i],MAKELPARAM(key.modifiers,key.key));
        };
        app.Dispatch(dock,WM_LBUTTONDOWN,MK_LBUTTON,hit());
        app.Dispatch(dock,WM_LBUTTONUP,0,hit());
        verify(app.mission_.Active() && app.mission_.Scope()==MissionScope::All && !app.stage_.Enabled());
        hotkey(1);
        verify(app.mission_.Active() && app.mission_.Scope()==MissionScope::Current);
        hotkey(1);
        verify(!app.mission_.Active() && app.refreshAfterMission_);
        app.ApplySetting({{},Opt::MissionPinned});
        verify(!m.missionPinned && std::ranges::find(dock.layout.buttons,Action::Mission,&Button::action)==dock.layout.buttons.end());
        using Gesture=TouchpadGesture::Event;
        app.Dispatch(app.board_,touchpadEvent,WPARAM(Gesture::Spread),0);
        verify(!app.mission_.Active());
        app.OnTouchpad(Gesture::Spread);
        app.OnTouchpad(Gesture::Spread);
        verify(app.mission_.Active() && app.mission_.Scope()==MissionScope::All);
        app.OnTouchpad(Gesture::Pinch);
        app.OnTouchpad(Gesture::Pinch);
        verify(!app.mission_.Active());
        app.ApplySetting({{},Opt::MissionGestures});
        app.OnTouchpad(Gesture::Spread);
        verify(!m.missionGestures && !app.mission_.Active());
        hotkey(1);
        verify(app.mission_.Active() && app.mission_.Scope()==MissionScope::Current);
        app.ApplySetting({{},Opt::MissionGestures});
        app.OnTouchpad(Gesture::Spread);
        verify(app.mission_.Active() && app.mission_.Scope()==MissionScope::All);
        app.OnTouchpad(Gesture::Pinch);
        app.ApplySetting({{},Opt::MissionPinned});
        verify(!app.mission_.Active() && m.missionPinned && m.missionGestures);
        const auto rendered=app.renders_;
        app.Timer(App::WindowsRefresh);
        verify(!app.refreshAfterMission_ && app.renders_>rendered);
        WindowItem target;
        target.handle=settingsWindow;
        target.processId=GetCurrentProcessId();
        auto other=target;
        other.processId++;
        app.missionReturn_={target.handle,target.processId,0xffffff80u};
        verify(!app.missionReturn_.Consume(nullptr,0xffffff86u) && !app.missionReturn_.Consume(&other,0xffffff88u));
        verify(app.missionReturn_.Consume(&target,80) && !app.missionReturn_.Consume(&target,90));
        app.missionReturn_={target.handle,target.processId,111};
        verify(!app.missionReturn_.Consume(&target,950) && !app.missionReturn_.handle);
        // 在真实的独立窗口上跑完整返回链路。取消保留最小化，选择才复原窗口。
        ShowWindow(settingsWindow,SW_SHOWMINNOACTIVE);
        app.Timer(App::WindowsRefresh);
        verify(IsIconic(settingsWindow) && m.windows.size()==1 && m.minimized==std::vector<int>{0});
        const auto restoreEntry=[&](UINT key) {
            hotkey(0);
            auto overlay=FindWindowW(L"Lume.Mission",nullptr);
            verify(overlay && app.mission_.Active());
            SendMessageW(overlay,WM_KEYDOWN,key,0);
            MSG done{};
            verify(PeekMessageW(&done,app.board_.hwnd,missionDone,missionDone,PM_REMOVE)!=FALSE);
            verify(app.mission_.Pending(done.wParam));
            DispatchMessageW(&done);
            verify(!app.mission_.Active() && app.refreshQueued_ && app.settingsWindow_==settingsWindow);
            app.Timer(App::WindowsRefresh);
        };
        restoreEntry(VK_ESCAPE);
        verify(IsIconic(settingsWindow) && m.minimized.size()==1);
        restoreEntry(VK_RETURN);
        verify(!IsIconic(settingsWindow) && m.minimized.empty() && m.windows.size()==1 &&
               m.windows[0].handle==settingsWindow && !app.stage_.Enabled());
        app.SuspendBar(true);
        hotkey(0);
        verify(app.mission_.Active() && !m.showDock && !app.stage_.Enabled());
        hotkey(0);
        verify(!app.mission_.Active());
        press(0);
        set(VK_DELETE);
        verify(!m.missionKeys[0].key && !app.missionHotkeys_[0] && !view.keyUnavailable[0]);
        verify(RegisterHotKey(settingsWindow,102,MOD_NOREPEAT,VK_F22)!=FALSE);
        UnregisterHotKey(settingsWindow,102);
        std::puts("mission: fixed button, settings, independent hotkeys, validation, rollback, clear and independent operation");
    }
    void minimizedTiles(int dpi) {
        setup(dpi);
        m.width=1440;
        auto& tiles=app.dockThumbnails_;
        std::vector<WindowItem> windows;
        for (int i=0;i<5;++i) {
            auto& w=windows.emplace_back();
            w.title=L"独立窗口 "+std::to_wstring(i+1);
            w.appName=L"浏览器";
            w.exePath=self;
            w.icon=LoadIconW(nullptr,i%2?IDI_INFORMATION:IDI_WARNING);
            w.handle=CreateWindowExW(0,L"STATIC",w.title.c_str(),WS_OVERLAPPEDWINDOW,
                                     30,20,i==3?320:680+i*40,i==3?720:420,nullptr,nullptr,
                                     GetModuleHandleW(nullptr),nullptr);
            verify(w.handle!=nullptr);
            GetWindowThreadProcessId(w.handle,&w.processId);
            ShowWindow(w.handle,SW_SHOWNOACTIVATE);
            UpdateWindow(w.handle);
            ShowWindow(w.handle,SW_SHOWMINNOACTIVE);
            w.isMinimized=true;
        }
        const auto foreground=GetForegroundWindow();
        m.SetWindows(windows);
        verify(!m.DockCount() && m.minimized.size()==5 && m.Dock().count==5);
        app.PlaceDock(dock,m.Dock(),true);
        const auto host=tiles.Window();
        verify(host && IsWindowVisible(host) && GetWindow(host,GW_OWNER)==dock.hwnd);
        const auto badges=tiles.Badges();
        verify(badges && IsWindowVisible(badges) && GetWindow(badges,GW_OWNER)==host);
        verify((GetWindowLongPtrW(badges,GWL_EXSTYLE)&(WS_EX_LAYERED|WS_EX_TRANSPARENT))==(WS_EX_LAYERED|WS_EX_TRANSPARENT));
        verify(tiles.Count()==5 && tiles.Registrations()==5);
        const auto mask=CreateRectRgn(0,0,0,0);
        verify(mask!=nullptr);
        for (auto style:{DockStyle::Transparent,DockStyle::Frosted,DockStyle::Opaque}) {
            app.palette_.transparent=true;
            m.dockStyle=style;
            for (int step=0;step<=20;++step) {
                dock.layout=m.Dock(step/20.,5.+(step%4)*.5);
                dock.pointer.pressed=step==5?6:-1;
                app.PresentDock(dock);
                verify(tiles.Window()==host && tiles.Count()==5 && tiles.Registrations()==5);
                verify(GetWindowRgn(host,mask)==COMPLEXREGION);
                RECT r{},dockRect{};
                verify(GetWindowRect(host,&r) && GetWindowRect(dock.hwnd,&dockRect) &&
                       r.left==dockRect.left && r.top==dockRect.top);
                for (const auto& w:windows) {
                    const auto t=tiles.Find(w.handle);
                    const auto& f=t.frame;
                    verify(f.w>0 && f.h>0 && t.badge.w>0);
                    const POINT content{f.x+f.w/3,f.y+f.h/3};
                    verify(PtInRegion(mask,content.x,content.y));
                    verify(PtInRegion(mask,t.badge.x+t.badge.w/2,t.badge.y+t.badge.h/3));
                    verify(t.badge.bottom()==f.bottom() && t.badge.right()==f.right());
                    if (!step) {
                        verify(std::abs(f.h-MulDiv(60,dpi,96))<=2);
                        verify(std::abs(t.badge.w-MulDiv(13,dpi,96))<=1);
                    }
                    const POINT point{r.left+content.x,r.top+content.y};
                    const auto button=app.IndexAt(dock,content);
                    verify(button>=0 && dock.layout.buttons[button].action==Action::RestoreWindow &&
                           m.windows[dock.layout.buttons[button].index].handle==w.handle);
                    if (MonitorFromPoint(point,MONITOR_DEFAULTTONULL)) verify(WindowFromPoint(point)==dock.hwnd);
                    verify(IsIconic(w.handle) && GetForegroundWindow()==foreground);
                }
            }
        }
        DeleteObject(mask);
        verify(!app.presentFailures_);
        app.HideDock(dock);
        verify(!IsWindow(host) && !IsWindow(badges) && !tiles.Count());
        app.PlaceDock(dock,m.Dock(),true);
        verify(tiles.Count()==5 && IsWindowVisible(tiles.Window()));
        m.width=432;
        for (int page:{0,5,0}) {
            m.firstDock=page;
            app.PlaceDock(dock,m.Dock(),true);
            const auto showing=std::ranges::count(dock.layout.buttons,Action::RestoreWindow,&Button::action);
            verify((page==0 || showing>0) && showing<5 && tiles.Count()==size_t(showing));
            for (const auto& b:dock.layout.buttons) if (b.action==Action::RestoreWindow)
                verify(tiles.Find(m.windows[b.index].handle).frame.w>0);
        }
        m.width=1440;
        app.PlaceDock(dock,m.Dock(),true);
        verify(tiles.Count()==5);
        auto stale=windows;
        ++stale[1].processId;
        stale[2].stageParked=true;
        ShowWindow(windows[3].handle,SW_SHOWNOACTIVATE);
        DestroyWindow(windows[4].handle);
        m.SetWindows(stale);
        app.PlaceDock(dock,m.Dock(),true);
        verify(tiles.Count()==1 && tiles.Find(windows.front().handle).frame.w);
        if (SetWindowDisplayAffinity(windows.front().handle,WDA_MONITOR)) {
            app.PresentDock(dock);
            verify(!tiles.Window() && !tiles.Count());
            SetWindowDisplayAffinity(windows.front().handle,WDA_NONE);
        }
        m.SetWindows({});
        app.PlaceDock(dock,m.Dock(),true);
        verify(!tiles.Window() && !tiles.Count());
        for (const auto& w:windows) if (IsWindow(w.handle)) DestroyWindow(w.handle);
    }
    void dockToggle() {
        setup(96);
        verify(app.Create(app.control_,L"Lume.DockCheck.Control",L""));
        app.OpenSettings();
        const auto h=app.settingsWindow_;
        // 在私有桌面操作真实设置窗。用指定的点击前焦点模拟系统尚未送达的前台事件。
        const auto snapshot=app.windows_.Snapshot();
        const auto it=std::ranges::find(snapshot,h,&WindowItem::handle);
        verify(h && it!=snapshot.end() && it->isSettings && !it->isMinimized);
        m.SetWindows({*it});
        const Button icon{{},Action::Switch,0};
        auto check=[&](bool minimized,std::source_location line=std::source_location::current()) {
            MSG msg{};
            // 同线程的异步显示请求会在下一次读取消息时完成。
            while (PeekMessageW(&msg,h,0,0,PM_REMOVE)) DispatchMessageW(&msg);
            verify((IsIconic(h)!=FALSE)==minimized,line);
        };

        m.windows[0].isActive=true;
        app.Fire(dock,icon,app.bar_.hwnd);
        check(false);
        app.Control(true);
        verify(IsWindowVisible(app.control_.hwnd)!=FALSE);
        app.Fire(dock,icon,h);
        verify(!IsWindowVisible(app.control_.hwnd));
        check(false);
        app.active_=true;
        app.Fire(dock,icon,h);
        verify(!app.active_);
        check(false);

        // 定向还原、预览、侧栏和组合即使指向活动窗口也不能将它收起。
        app.Fire(dock,{{},Action::RestoreWindow,0},h);
        check(false);
        app.PlaceDock(dock,m.Dock(),true);
        auto& preview=app.dockPreview_;
        verify(preview.Show(dock.hwnd,m,0,{240,400},app.work_,96,false,app.fonts_));
        const auto picture=preview.visible_.front().picture;
        const auto pos=MAKELPARAM((picture.left+picture.right)/2,(picture.top+picture.bottom)/2);
        SendMessageW(preview.Window(),WM_LBUTTONDOWN,MK_LBUTTON,pos);
        SendMessageW(preview.Window(),WM_LBUTTONUP,0,pos);
        MSG picked{};
        verify(PeekMessageW(&picked,dock.hwnd,previewPicked,previewPicked,PM_REMOVE)!=FALSE);
        DispatchMessageW(&picked);
        verify(!preview.Window());
        check(false);
        verify(app.SwitchTo(dock,0,{},true,false,false,h));
        check(false);
        m.windows[0].snapGroup=1;
        verify(app.SwitchTo(dock,0,{},true,false,false,h));
        m.windows[0].snapGroup=0;
        check(false);
        app.Fire(app.rail_,icon,h);
        check(false);
        EnableWindow(h,FALSE);
        app.Fire(dock,icon,h);
        check(false);
        EnableWindow(h,TRUE);
        const auto style=GetWindowLongPtrW(h,GWL_STYLE);
        verify((style&WS_MINIMIZEBOX)!=0);
        SetWindowLongPtrW(h,GWL_STYLE,style&~WS_MINIMIZEBOX);
        app.Fire(dock,icon,h);
        check(false);
        SetWindowLongPtrW(h,GWL_STYLE,style);

        // 弹窗期间主窗口仍在台前，首次点击只激活。系统已交还焦点时，快照即使滞后也应收起。
        m.windows[0].isActive=false;
        m.windows[0].stillOnStage=true;
        app.Fire(dock,icon,app.board_.hwnd);
        check(false);
        app.Fire(dock,icon,h);
        check(true);
        auto next=m.windows;
        next[0].isMinimized=true;
        verify(m.NewlyMinimized(next)==0);
        m.SetWindows(next);
        verify(m.minimized==std::vector<int>{0});
        app.Fire(dock,{{},Action::RestoreWindow,0},h);
        check(false);
        m.windows[0].isActive=true;
        m.windows[0].isMinimized=false;
        app.Fire(dock,icon,h);
        check(true);
        app.Fire(dock,icon,h);
        check(false);

        // 入场转场未结束时，系统可能还没有报告新前台。连点同一图标应反向收起。
        app.rail_.band.screen=m.windows[0].monitor;
        auto& transition=app.rail_.strip.transition;
        verify(transition.Start(h,{120,300,176,356},false));
        app.Fire(dock,icon,nullptr);
        check(true);
        verify(!transition.Active());
        DestroyWindow(h);
    }
    void groupedPreview() {
        setup(96);
        m.width=454;
        app.animations_=false;
        std::vector<WindowItem> all;
        for (int i=0;i<11;++i) {
            auto& item=all.emplace_back();
            item.exePath=i==8?L"C:\\Demo\\other.exe":self;
            item.title=i<2?L"同名窗口":L"面板测试 "+std::to_wstring(i);
            item.handle=CreateWindowExW(0,L"STATIC",item.title.c_str(),WS_OVERLAPPEDWINDOW,24,35,
                i%2?300:640,i%2?500:360,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
            item.threadId=GetWindowThreadProcessId(item.handle,&item.processId);
            verify(item.handle && item.threadId);
            item.isMinimized=i==3 || i==7;
            item.stageParked=i==3;
            ShowWindow(item.handle,item.isMinimized?SW_SHOWMINNOACTIVE:SW_SHOWNOACTIVATE);
        }
        ShowWindow(all[9].handle,SW_HIDE);
        const auto away=all.back();
        all.pop_back();
        m.SetWindows(all,{away});
        app.PlaceDock(dock,m.Dock(),true);
        auto& p=app.dockPreview_;
        auto show=[&](int i,int dpi,int width) {
            verify(p.Show(dock.hwnd,m,i,{51,690},{0,0,width,720},dpi,false,app.fonts_));
            verify(p.Source()==all[i].Identity() && p.Valid());
        };
        const auto fg=GetForegroundWindow();
        for (int scale:{96,120,144,192}) {
            show(7,scale,1520);
            verify(p.windows_.size()==8 && p.Count()<=6 && p.page_>0);
            verify(p.visible_.back().index==7 && p.windows_[7].handle==all[7].handle);
            std::vector<HWND> sources;
            do {
                std::vector<HTHUMBNAIL> thumbs;
                for (const auto& tile:p.visible_) {
                    const auto& item=p.windows_[tile.index];
                    SIZE actual{};
                    verify(tile.thumb && SUCCEEDED(DwmQueryThumbnailSourceSize(tile.thumb.get(),&actual)));
                    verify(actual.cx>0 && actual.cy>0 && item.title==all[tile.index].title);
                    verify(!IsRectEmpty(&tile.label) && !IsRectEmpty(&tile.picture) && tile.label.bottom<=tile.picture.top);
                    verify(std::ranges::find(sources,item.handle)==sources.end());
                    verify(std::ranges::find(thumbs,tile.thumb.get())==thumbs.end());
                    sources.push_back(item.handle);
                    thumbs.push_back(tile.thumb.get());
                }
                if (!p.page_) break;
                verify(p.Scroll(-WHEEL_DELTA));
            } while (true);
            verify(sources.size()==8 && GetForegroundWindow()==fg && IsIconic(all[3].handle) && IsIconic(all[7].handle));
            p.Hide();
        }
        auto click=[&](RECT r) {
            auto pos=MAKELPARAM((r.left+r.right)/2,(r.top+r.bottom)/2);
            SendMessageW(p.Window(),WM_LBUTTONDOWN,MK_LBUTTON,pos);
            SendMessageW(p.Window(),WM_LBUTTONUP,0,pos);
        };
        // 点击应用图标和最小化缩略图都立即关闭悬停预览，并停止离开检查。
        for (auto action:{Action::Switch,Action::RestoreWindow,Action::LaunchPin}) {
            show(5,96,1920);
            verify(SetTimer(app.board_.hwnd,App::PreviewLeave,80,nullptr)!=0);
            app.Fire(dock,{{},action,5});
            verify(!p.Window() && !KillTimer(app.board_.hwnd,App::PreviewLeave));
        }
        show(5,96,1920);
        const auto original=p.bounds_;
        const auto first=p.visible_[0].thumb.get();
        tabs::List labels{p.Source(),{{{1},L"当前标签",true},{{2},L"未打开的标签"}}};
        p.SetTabs(p.Token(),labels);
        verify(!IsRectEmpty(&p.toggle_) && p.Count()==6 && p.visible_[0].thumb.get()==first);
        const POINT point{original.left+(p.toggle_.left+p.toggle_.right)/2,original.top+(p.toggle_.top+p.toggle_.bottom)/2};
        click(p.toggle_);
        verify(p.Contains(point) && p.rows_.size()==2 && p.Count()==1 && p.inTabs_);
        click(p.toggle_);
        verify(!p.inTabs_ && p.Count()==6 && EqualRect(&original,&p.bounds_));
        const auto current=p.visible_[0].thumb.get();
        verify(SetWindowTextW(all[1].handle,L"修改标题")!=FALSE);
        p.Refresh(m);
        verify(p.windows_[1].title==L"修改标题" && p.visible_[0].thumb.get()==current);
        if (SetWindowDisplayAffinity(all[2].handle,WDA_MONITOR)) {
            verify(!p.Valid());
            p.Refresh(m);
            verify(p.Valid() && p.windows_.size()==7);
            verify(std::ranges::find(p.windows_,all[2].handle,&WindowItem::handle)==p.windows_.end());
            SetWindowDisplayAffinity(all[2].handle,WDA_NONE);
        }
        // 在图标页外选择最小化的同应用窗口，不能错误激活悬停来源。
        show(0,96,1520);
        verify(std::ranges::none_of(dock.layout.buttons,[](const auto& b){
            return b.action==Action::RestoreWindow && b.index==7;
        }));
        verify(p.Scroll(WHEEL_DELTA) && p.visible_.back().index==7);
        click(p.visible_.back().picture);
        MSG msg{};
        verify(PeekMessageW(&msg,dock.hwnd,previewPicked,previewPicked,PM_REMOVE));
        DispatchMessageW(&msg);
        verify(!p.Window() && app.restoring_==all[7].Identity() && IsIconic(all[3].handle));
        show(1,96,1520);
        click(p.visible_.front().label);
        DestroyWindow(all[0].handle);
        WindowIdentity target{};
        tabs::Key key;
        verify(!p.Pick(p.Token(),target,key) && !p.Window());
        for (const auto& item:all) if (IsWindow(item.handle)) DestroyWindow(item.handle);
        DestroyWindow(away.handle);
    }
    void minimizedPreview() {
        setup(144);
        WindowItem src;
        src.title=L"窗口预览测试";
        src.handle=CreateWindowExW(0,L"STATIC",src.title.c_str(),WS_OVERLAPPEDWINDOW,
                                    120,100,640,480,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        verify(src.handle!=nullptr);
        GetWindowThreadProcessId(src.handle,&src.processId);
        ShowWindow(src.handle,SW_SHOWMINNOACTIVE);
        src.isMinimized=true;
        auto other=src;
        other.handle=reinterpret_cast<HWND>(UINT_PTR{42});
        m.SetWindows({other,src});
        app.PlaceDock(dock,m.Dock(),true);
        const auto dest=app.MinimizedIcon(src.handle);
        const auto first=app.MinimizedIcon(other.handle);
        verify(!IsRectEmpty(&dest) && !IsRectEmpty(&first) && first.right<dest.left);
        app.animations_=false;
        app.AnimateMinimize(1,{120,100,760,580});
        verify(!app.genie_.Active());
        app.animations_=true;
        app.AnimateMinimize(1,{120,100,760,580});
        if (app.genie_.Active()) {
            verify(app.genie_.Source()==src.handle && app.Animating() && app.clock_.Pending());
            ShowWindow(src.handle,SW_SHOWNOACTIVATE);
            app.Frame();
            verify(!app.genie_.Active());
            ShowWindow(src.handle,SW_SHOWMINNOACTIVE);
        }
        auto& p=app.dockPreview_;
        for (int scale:{96,120,144,192}) {
            for (int x:{0,640,1280}) {
                const auto fg=GetForegroundWindow();
                verify(p.Show(dock.hwnd,m,1,{x,675},{0,0,1280,720},scale,x==0,app.fonts_));
                RECT r{};
                verify(GetWindowRect(p.Window(),&r) && IsWindowVisible(p.Window()) &&
                       r.left>=0 && r.right<=1280 && r.top>=0 && r.bottom<675 && r.right>r.left);
                verify(IsIconic(src.handle) && GetForegroundWindow()==fg);
                const auto old=p.Window();
                p.Hide();
                verify(!p.Window() && !IsWindow(old));
            }
        }
        ++m.windows[1].processId;
        verify(!p.Show(dock.hwnd,m,1,{50,700},app.work_,96,false,app.fonts_));
        --m.windows[1].processId;
        m.windows[1].stageParked=true;
        verify(p.Show(dock.hwnd,m,1,{50,700},app.work_,96,false,app.fonts_));
        const auto stale=p.Token();
        p.Hide();
        m.windows[1].stageParked=false;
        ShowWindow(src.handle,SW_SHOWNOACTIVATE);
        m.windows[1].isMinimized=false;
        for (int dpi:{96,120,144,192}) {
            const auto foreground=GetForegroundWindow();
            verify(p.Show(dock.hwnd,m,1,{50,700},{0,0,1240,720},dpi,false,app.fonts_));
            const auto token=p.Token();
            tabs::List list{src.Identity()};
            auto image=std::make_shared<tabs::Image>();
            image->width=80;image->height=40;image->pixels.resize(80*40,0x22aa66);
            for (int i=0;i<17;++i) list.items.push_back({{77,i},L"同名页面",i==9,i==1?image:nullptr});
            auto click=[&](RECT area){
                const auto pos=MAKELPARAM((area.left+area.right)/2,(area.top+area.bottom)/2);
                SendMessageW(p.Window(),WM_LBUTTONDOWN,MK_LBUTTON,pos);
                SendMessageW(p.Window(),WM_LBUTTONUP,0,pos);
            };
            const auto handle=p.visible_.front().thumb.get();
            const auto original=p.bounds_;
            p.SetTabs(stale,list);
            verify(p.tabs_.empty() && p.visible_.size()==1 && IsRectEmpty(&p.toggle_));
            p.SetTabs(token,list);
            verify(p.visible_.size()==1 && p.tabs_.size()==17 && !p.inTabs_ && p.rows_.empty());
            verify(!IsRectEmpty(&p.toggle_) && EqualRect(&p.bounds_,&original) && handle &&
                   p.visible_.front().thumb.get()==handle);
            click(p.toggle_);
            verify(p.inTabs_ && p.rows_.size()>1 && p.page_==9/p.perPage_);
            verify(std::ranges::any_of(p.rows_,[](const auto& row){return row.index==9;}));
            while (p.page_>0) SendMessageW(p.Window(),WM_MOUSEWHEEL,MAKEWPARAM(0,WHEEL_DELTA),0);
            verify(p.rows_.front().index==0);
            UpdateWindow(p.Window());
            RECT r{};
            verify(GetWindowRect(p.Window(),&r) && p.Contains({r.left+45,r.top+60}));
            verify(GetForegroundWindow()==foreground && !IsIconic(src.handle));
            click(p.forward_);
            verify(p.page_==1);
            click(p.back_);
            verify(!p.page_ && p.pending_<0);
            p.Hover(1);
            verify(p.Cached()==1);
            UpdateWindow(p.Window());
            p.Hover(0);
            verify(p.Cached()==-1 && p.visible_.front().thumb);
            click(p.toggle_);
            verify(!p.inTabs_ && p.visible_.size()==1 && p.rows_.empty());
            click(p.toggle_);
            while (p.page_>0) click(p.back_);
            click(p.rows_[1].area);
            WindowIdentity target;
            tabs::Key tab;
            verify(!p.Pick(stale,target,tab));
            verify(p.Pick(token,target,tab) && target==src.Identity() && tab==list.items[1].key && !p.Window());
        }
        m.windows[1].isMinimized=true;
        ShowWindow(src.handle,SW_SHOWMINNOACTIVE);
        app.animations_=false;
        app.PlaceDock(dock,m.Dock(),true);
        verify(p.Show(dock.hwnd,m,1,{50,700},app.work_,96,false,app.fonts_));
        const auto slot=std::ranges::find_if(dock.layout.buttons,[](const auto& b){
            return b.action==Action::RestoreWindow && b.index==1;
        });
        verify(slot!=dock.layout.buttons.end());
        const auto hoverToken=p.Token();
        app.SetHot(dock,int(slot-dock.layout.buttons.begin()));
        app.SetHot(dock,-1);
        app.SetHot(dock,int(slot-dock.layout.buttons.begin()));
        verify(p.Token()==hoverToken && hoverToken);
        const auto picture=p.visible_[0].picture;
        const auto click=MAKELPARAM(picture.left+2,picture.top+2);
        SendMessageW(p.Window(),WM_LBUTTONDOWN,MK_LBUTTON,click);
        SendMessageW(p.Window(),WM_LBUTTONUP,0,click);
        MSG msg{};
        while (PeekMessageW(&msg,dock.hwnd,previewPicked,previewPicked,PM_REMOVE)) DispatchMessageW(&msg);
        verify(!p.Window());
        DestroyWindow(src.handle);
    }
    void appMenu() {
        setup(120);
        WindowItem w;
        w.handle=reinterpret_cast<HWND>(UINT_PTR(-1));
        w.processId=0x7fffffff;
        w.title=L"测试窗口 & 示例";
        w.appName=L"示例浏览器";
        w.exePath=L"C:\\Demo\\chrome.exe";
        w.icon=LoadIconW(nullptr,IDI_INFORMATION);
        m.SetWindows({w});
        app.PlaceDock(dock,m.Dock(),true);
        const auto index=int(&item(dock.layout,0)-dock.layout.buttons.data());
        const auto point=at(dock.layout.buttons[index].box,app.dpi_);
        const auto where=MAKELPARAM(point.x,point.y);
        struct Popup {int enter{},measure{},draw{},exit{};bool keys{};} popup;
        const SUBCLASSPROC inspect=[](HWND h,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data)->LRESULT {
            auto& seen=*reinterpret_cast<Popup*>(data);
            if (msg==WM_ENTERMENULOOP) ++seen.enter;
            if (msg==WM_EXITMENULOOP) ++seen.exit;
            if (msg==WM_INITMENUPOPUP) {
                const auto n=SendMessageW(h,WM_MENUCHAR,MAKEWPARAM('N',MF_POPUP),wp);
                const auto i=SendMessageW(h,WM_MENUCHAR,MAKEWPARAM('I',MF_POPUP),wp);
                seen.keys=HIWORD(n)==MNC_EXECUTE && HIWORD(i)==MNC_EXECUTE && LOWORD(i)==LOWORD(n)+1;
            }
            const auto handled=DefSubclassProc(h,msg,wp,lp);
            if (handled && msg==WM_MEASUREITEM) ++seen.measure;
            if (handled && msg==WM_DRAWITEM) ++seen.draw;
            return handled;
        };
        verify(SetWindowSubclass(dock.hwnd,inspect,1,reinterpret_cast<DWORD_PTR>(&popup))!=0);
        auto request=[&] {
            app.Dispatch(dock,WM_RBUTTONDOWN,MK_RBUTTON,where);
            app.Dispatch(dock,WM_RBUTTONUP,0,where);
            verify(app.taskMenu_.worker.joinable());
            MSG reply{};
            const auto until=GetTickCount64()+3000;
            while (!PeekMessageW(&reply,app.board_.hwnd,taskMenuReady,taskMenuReady,PM_REMOVE)) {
                verify(GetTickCount64()<until);
                Sleep(5);
            }
            return reply;
        };
        auto reply=request();
        // 推迟的返回结果不能把操作交给刚好占据原位置的新进程。
        ++m.windows[0].processId;
        DispatchMessageW(&reply);
        verify(!app.taskMenu_.worker.joinable() && !popup.enter && !app.menuOpen_);
        reply=request();
        // 独立桌面的真实弹出菜单。只结束本线程菜单循环，绝不执行应用命令。
        auto timer=SetTimer(nullptr,0,180,[](HWND,UINT,UINT_PTR,DWORD){EndMenu();});
        verify(timer!=0);
        DispatchMessageW(&reply);
        KillTimer(nullptr,timer);
        RemoveWindowSubclass(dock.hwnd,inspect,1);
        std::printf("dock popup enter=%d exit=%d measure=%d draw=%d keys=%d\n",
                    popup.enter,popup.exit,popup.measure,popup.draw,int(popup.keys));
        verify(popup.enter==1 && popup.exit==1 && popup.keys && popup.measure>5 && popup.draw>5);
        verify(!app.taskMenu_.worker.joinable() && !app.menuOpen_ && !app.taskStyle_);
    }
    void press(int slot) {
        const auto p=at(item(dock.layout,slot).box,app.dpi_);
        SendMessageW(dock.hwnd,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(p.x,p.y));
        verify(app.drag_.source==&dock && app.drag_.button.dockSlot==slot);
    }
    void drag(int slot,Box target,bool cancel=false,bool skipMove=false) {
        const auto p=at(target,app.dpi_);
        const int source=m.DockWindow(slot);
        auto iconRect=[&](const Layout& layout,int i) {
            auto icon=item(layout,i).icon;
            icon.x+=layout.bounds.x;
            icon.y+=layout.bounds.y;
            return icon.pixels(app.dpi_);
        };
        RECT prediction{};
        int landingSlot=-1;
        press(slot);
        auto point=p;
        verify(ClientToScreen(dock.hwnd,&point)!=FALSE);
        if (!skipMove) {
            app.DragMotion(point);
            verify(app.drag_.moved && app.drag_.dock && app.drag_.ghost);
            app.AdvanceDock(dock,Clock::now()+std::chrono::milliseconds(100));
            verify(!app.presentFailures_);
            const auto& preview=app.drag_.dock->Preview();
            const auto drop=app.drag_.dock->Drop();
            const bool landing=drop.position>=0 && (drop.pin || source>=0);
            verify((item(preview,slot).action==Action::DockGap)==landing);
            if (landing) {
                prediction=iconRect(preview,slot);
                landingSlot=drop.position+(drop.pin?0:m.PinnedCount()-int(m.Pinned(slot)));
            }
        }
        if (cancel) SendMessageW(dock.hwnd,WM_CANCELMODE,0,0);
        else SendMessageW(dock.hwnd,WM_LBUTTONUP,0,MAKELPARAM(p.x,p.y));
        verify(!app.drag_.source && !app.drag_.dock && !app.drag_.ghost && !GetCapture() && !app.presentFailures_);
        if (!cancel && landingSlot>=0) {
            verify(m.DockWindow(landingSlot)==source);
            const auto actual=iconRect(dock.layout,landingSlot);
            verify(EqualRect(&prediction,&actual)!=FALSE);
        }
    }
    void run(int dpi,HANDLE signal) {
        setup(dpi);
        const auto original=dock.layout.bounds;
        auto left=[&]{return dock.layout.buttons[1].box;};
        auto right=[&]{return dock.layout.buttons.back().box;};
        const auto pointer=at(item(dock.layout,2).box,dpi);
        app.AimDock(dock,&pointer);
        app.AdvanceDock(dock,Clock::now()+std::chrono::milliseconds(300));
        verify(dock.layout.viewport.y>0);
        drag(2,left(),true);
        verify(dock.layout.bounds==original && !app.Animating());
        verify(m.pins.empty() && !app.dirty_);
        drag(2,{0,-230,10,10});
        verify(m.pins.empty() && !app.dirty_);
        drag(2,left(),false,true);
        verify(m.PinnedCount()==1 && m.pins.front().target.path==self && m.DockWindow(0)==2);
        verify(m.DockCount()==4 && dock.layout.bounds==original && app.dirty_);
        drag(1,left());
        verify(m.PinnedCount()==2 && m.DockWindow(0)==0 && m.DockWindow(1)==2);
        drag(1,left());
        verify(m.DockWindow(0)==2 && m.DockWindow(1)==0);
        drag(1,right());
        verify(m.PinnedCount()==1 && m.DockWindow(3)==0);
        const auto objects=[](DWORD kind) { return GetGuiResources(GetCurrentProcess(),kind); };
        const auto windows=objects(GR_USEROBJECTS),graphics=objects(GR_GDIOBJECTS);
        for (int k=0;k<48;++k) {
            drag(0,right());
            verify(m.pins.empty() && m.DockWindow(3)==2);
            drag(3,left());
            verify(m.PinnedCount()==1 && m.pins[0].target.path==self && m.DockWindow(0)==2);
        }
        verify(windows && graphics && objects(GR_USEROBJECTS)<=windows && objects(GR_GDIOBJECTS)<=graphics);
        app.Save();
        verify(!app.dirty_);
        m.SetWindows({});
        verify(m.Load(app.settings_) && m.PinnedCount()==1 && m.pins[0].target.path==self);
        app.PlaceDock(dock,m.Dock(),true);
        app.LoadPinIcons();
        app.PinIconsReady();
        verify(m.DockIcon(0) && m.DockWindow(0)==-1 && item(dock.layout,0).action==Action::LaunchPin);
        const auto p=at(item(dock.layout,0).box,dpi);
        press(0);
        SendMessageW(dock.hwnd,WM_LBUTTONUP,0,MAKELPARAM(p.x,p.y));
        verify(WaitForSingleObject(signal,4500)==WAIT_OBJECT_0);
        drag(0,right());
        verify(!m.DockCount() && dock.layout.buttons.size()==5);
        app.Save();
        verify(m.Load(app.settings_) && !m.PinnedCount());
        std::printf("dpi=%d, sustained=48, canceled=2, iconReload=1, launchSelf=1, presents=%d, failed=%d\n",
                    dpi,app.presents_,app.presentFailures_);
    }
};
} // namespace lume

int wmain(int argc,wchar_t** argv) {
    using namespace lume;
    wchar_t name[100]{};
    if (GetEnvironmentVariableW(signalName,name,100)) {
        if (!std::wstring_view(name).starts_with(L"Local\\Lume.DockCheck.")) return 41;
        auto event=OpenEventW(EVENT_MODIFY_STATE,FALSE,name);
        const bool ok=event && SetEvent(event);
        if (event) CloseHandle(event);
        return ok?0:42;
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const auto original=GetThreadDesktop(GetCurrentThreadId());
    const auto id=L"Lume.DockCheck."+std::to_wstring(GetCurrentProcessId());
    const bool names=argc==2 && std::wstring_view(argv[1])==L"--zone-name";
    HDESK desktop{};
    if (names) {
        STARTUPINFOW si{sizeof(si)};
        GetStartupInfoW(&si);
        DWORD bytes{};
        if (!(si.dwFlags&STARTF_USESHOWWINDOW) || si.wShowWindow!=SW_HIDE || !si.lpDesktop ||
            !GetUserObjectInformationW(original,UOI_NAME,name,sizeof(name),&bytes) ||
            !std::wstring_view(name).starts_with(L"Lume.DockCheck.") || std::wstring_view(name)!=si.lpDesktop) return 5;
    } else {
        desktop=CreateDesktopW(id.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
        if (!desktop || !SetThreadDesktop(desktop)) return 77;
        if (!checkHiddenStartup(id)) return 6;
    }
    // 本线程不需要文字输入，隔离输入法按需加载的异步窗口和图形资源。
    ImmDisableIME(GetCurrentThreadId());
    if (FAILED(OleInitialize(nullptr))) return 2;
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token,&input,nullptr)!=Gdiplus::Ok) return 3;
    const auto signal=L"Local\\"+id;
    const auto event=CreateEventW(nullptr,FALSE,FALSE,signal.c_str());
    if (!event || !SetEnvironmentVariableW(signalName,signal.c_str())) return 4;
    int code=0;
    try {
        if (names) PanelTest{}.zoneName();
        else {
            PanelTest{}.firstOpen();
            PanelTest{}.workers();
            PanelTest{}.startupScan();
            PanelTest{}.shellRetries();
            PanelTest{}.startupChecks();
            PanelTest{}.appMenu();
            PanelTest{}.dockToggle();
            PanelTest{}.groupedPreview();
            PanelTest{}.minimizedPreview();
            for (int dpi:{96,120,144,192}) PanelTest{}.minimizedTiles(dpi);
            std::puts("dock: five minimized windows, zoom, hit testing, clipping, paging and cleanup at four scales");
            for (int dpi:{96,120,144,192}) PanelTest{}.statusArea(dpi);
            PanelTest{}.floatingToolbar();
            PanelTest{}.missionButton();
            checkMonitorFocus();
            PanelTest{}.screenEdges();
            for (int dpi:{96,120,144,192}) PanelTest{}.zoneDrag(dpi);
            std::puts("zone windows: snap, cancel, resize and unchanged neighbors at four scales");
            for (int dpi:{96,120,144,192}) PanelTest{}.run(dpi,event);
        }
    } catch(const std::exception& e) {std::fprintf(stderr,"%s\n",e.what());code=1;}
    SetEnvironmentVariableW(signalName,nullptr);
    CloseHandle(event);
    Gdiplus::GdiplusShutdown(token);
    OleUninitialize();
    if (desktop) {
        SetThreadDesktop(original);
        CloseDesktop(desktop);
    }
    return code;
}
