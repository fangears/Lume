#include "TaskMenu.h"
#include <algorithm>
#include <shlwapi.h>
#include <objidl.h>
#include <gdiplus.h>

namespace lume::menu {
namespace {
using C=Command;
bool systemHost(const WindowItem& app) {
    const auto file=PathFindFileNameW(app.exePath.c_str());
    if (!file || !*file) return true;
    for (const auto name:{L"explorer.exe",L"ApplicationFrameHost.exe",L"ShellExperienceHost.exe",
                         L"StartMenuExperienceHost.exe",L"WindowsTerminalHost.exe",L"RuntimeBroker.exe",
                         L"SystemSettings.exe",L"conhost.exe",L"taskmgr.exe",L"dwm.exe",L"Lume.exe"})
        if (!_wcsicmp(file,name)) return true;
    return false;
}
bool current(const WindowItem& app) {
    DWORD pid{};
    return app.handle && app.processId &&
        (app.processId!=GetCurrentProcessId() || (app.isSettings && IsSettingsWindow(app.handle))) &&
        GetWindowThreadProcessId(app.handle,&pid) && pid==app.processId && IsWindowVisible(app.handle) &&
        app.handle==GetAncestor(app.handle,GA_ROOT) && app.handle!=GetShellWindow();
}
// 统一按 18 像素画布绘图。旧系统符号字体可能缺少“结束任务”等字形。
void actionIcon(HDC dc,C kind,int x,int y,int side,COLORREF ink) {
    using namespace Gdiplus;
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.TranslateTransform(float(x),float(y)-side*.5f);
    g.ScaleTransform(side/18.f,side/18.f);
    Color color(255,GetRValue(ink),GetGValue(ink),GetBValue(ink));
    Pen line(color,1.22f);
    line.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
    line.SetLineJoin(LineJoinRound);
    SolidBrush fill(color);
    auto stroke=[&](std::initializer_list<PointF> path) {g.DrawLines(&line,path.begin(),int(path.size()));};
    switch (kind) {
    case C::Pin: case C::Unpin:
        stroke({{2,16},{7,11}});
        stroke({{9,2},{16,9},{14,9},{10,13},{10,15},{3,8},{5,8},{9,4},{9,2}});
        if (kind==C::Unpin) {
            stroke({{2,2},{16,16}});
        }
        break;
    case C::PrivateWindow: {
        const PointF hat[]{{3,8},{5,2},{9,3},{13,2},{15,8}};
        g.FillPolygon(&fill,hat,5);
        stroke({{1,8},{17,8}});
        g.DrawEllipse(&line,2,10,5,5);
        g.DrawEllipse(&line,11,10,5,5);
        stroke({{7,12},{9,11.5f},{11,12}});
        break;
    }
    case C::EndTask:
        g.DrawEllipse(&line,2,2,14,14);
        stroke({{4,4},{14,14}});
        break;
    case C::NativeTray:
        g.DrawRectangle(&line,1,3,16,12);
        stroke({{1,11},{17,11}});
        stroke({{4,13},{6,13}});
        break;
    case C::Minimize:
        stroke({{3,9},{15,9}});
        break;
    case C::Personal: case C::OpenDesktop: case C::Downloads: case C::Documents: case C::Pictures:
    case C::Reveal:
        stroke({{2,14},{2,4},{3,3},{7,3},{9,5},{15,5},{16,6},{16,8}});
        stroke({{2,14},{4,8},{17,8},{15,15},{3,15},{2,14}});
        break;
    case C::Document:
        stroke({{4,16},{4,2},{11,2},{15,6},{15,16},{4,16}});
        stroke({{10,2},{10,7},{15,7}});
        stroke({{7,10},{12,10}});
        stroke({{7,13},{11,13}});
        break;
    case C::CloseAll:
        stroke({{2,12},{2,2},{12,2}});
        g.DrawRectangle(&line,5,5,11,11);
        stroke({{8,8},{13,13}});
        stroke({{13,8},{8,13}});
        break;
    case C::CloseWindow:
        stroke({{3,3},{15,15}});
        stroke({{15,3},{3,15}});
        break;
    default:
        g.DrawRectangle(&line,2,3,14,12);
        stroke({{2,6},{16,6}});
        break;
    }
}
}

WindowItem TaskItem(const Model& m,const Button& b) {
    if (b.action==Action::Directory) {
        wchar_t dir[MAX_PATH]{};
        const auto n=GetWindowsDirectoryW(dir,MAX_PATH);
        if (!n || n>=MAX_PATH) return {};
        WindowItem explorer;
        explorer.exePath=std::wstring(dir)+L"\\explorer.exe";
        explorer.appName=L"文件资源管理器";
        return explorer;
    }
    if (b.action==Action::LaunchPin && m.Pinned(b.dockSlot)) {
        const auto& p=m.pins[b.dockSlot];
        WindowItem item;
        item.exePath=p.target.path;
        item.appId=p.target.appId;
        item.appName=p.target.name;
        item.icon=p.icon.get();
        return item;
    }
    if (b.action==Action::Switch || b.action==Action::RestoreWindow)
        if (const auto* w=m.DockItem(b.index)) return *w;
    return {};
}

std::vector<Entry> TaskRows(const Model& m,const Button& b,const WindowItem& item,
                            std::span<const TaskbarDocument> documents) {
    std::vector<Entry> rows;
    const auto target=DockTarget::From(item);
    const auto members=item.handle?m.DockMembers(b.index):std::vector<int>{};
    auto section=[&](const wchar_t* name) {
        if (!rows.empty()) rows.push_back({C::Separator,{},0,false,false});
        rows.push_back({C::Heading,name,0,false,false});
    };
    const bool explorer=!_wcsicmp(PathFindFileNameW(item.exePath.c_str()),L"explorer.exe");
    if (explorer) {
        section(L"常用位置");
        rows.push_back({C::Personal,L"个人目录"});
        rows.push_back({C::OpenDesktop,L"桌面目录"});
        rows.push_back({C::Downloads,L"下载"});
        rows.push_back({C::Documents,L"文档"});
        rows.push_back({C::Pictures,L"图片"});
    }
    if (target.CanOpenDocuments()) for (bool frequent:{false,true}) {
        bool first=true;
        for (size_t i=0;i<std::min<size_t>(6,documents.size());++i) {
            const auto& file=documents[i];
            if (file.frequent!=frequent || file.title.empty() || file.path.empty()) continue;
            if (first) section(frequent?L"常用":L"最近使用");
            first=false;
            rows.push_back({C::Document,file.title,int(i)});
        }
    }
    if (target.Argument(DockTask::NewWindow) || target.Argument(DockTask::PrivateWindow)) {
        section(L"任务");
        if (target.Argument(DockTask::NewWindow)) rows.push_back({C::NewWindow,L"打开新的窗口(N)"});
        if (target.Argument(DockTask::PrivateWindow)) rows.push_back({C::PrivateWindow,L"打开新的无痕窗口(I)"});
    }
    if (item.handle) {
        section(L"窗口");
        for (const auto i:members) {
            const auto& w=*m.DockItem(i);
            auto where=m.DockLocation(i);
            const auto label=(where.empty()?L"":where+L"  ·  ")+(w.title.empty()?w.appName:w.title);
            rows.push_back({C::Window,label,i,w.isActive});
        }
        if (!item.isMinimized && size_t(b.index)<m.windows.size()) rows.push_back({C::Minimize,L"最小化此窗口"});
    }
    if (!rows.empty()) rows.push_back({C::Separator,{},0,false,false});
    if (target.Valid()) rows.push_back({C::Launch,target.name.empty()?L"打开应用":target.name});
    // 最小化窗口是独立的还原入口，固定操作仍以应用为单位。
    const auto pin=std::ranges::find_if(m.pins,[&](const DockPin& p){return target.Same(p.target);});
    if (pin!=m.pins.end()) rows.push_back({C::Unpin,L"从程序坞取消固定",int(pin-m.pins.begin())});
    else if (m.CanPin(target)) rows.push_back({C::Pin,L"固定到程序坞",b.dockSlot});
    if (!item.exePath.empty() && !explorer) rows.push_back({C::Reveal,L"打开文件所在位置"});
    if (!item.isSettings && m.HideNativeTaskbar() && m.systemHidden)
        rows.push_back({C::NativeTray,L"临时显示系统任务栏"});
    if (item.handle) {
        if (!item.isSettings && !systemHost(item)) rows.push_back({C::EndTask,L"结束任务…"});
        rows.push_back({C::CloseWindow,L"关闭窗口",b.index});
        if (members.size()>1) rows.push_back({C::CloseAll,L"关闭所有窗口"});
    }
    return rows;
}

bool CloseTask(const WindowItem& item) {
    return current(item) && PostMessageW(item.handle,WM_CLOSE,0,0);
}

bool CanEndTask(const WindowItem& item) {
    return item.processId!=GetCurrentProcessId() && !item.isSettings && current(item) && !systemHost(item);
}

bool EndTask(HWND owner,const WindowItem& item) {
    if (!CanEndTask(item)) return false;
    // 保持同一进程句柄直至对话框关闭，避免进程编号复用。拒绝关键进程和代管窗口。
    HANDLE process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|PROCESS_TERMINATE,FALSE,item.processId);
    if (!process) return false;
    BOOL critical=TRUE;
    wchar_t path[2049]{};
    DWORD length=DWORD(std::size(path));
    bool ok=false;
    if (QueryFullProcessImageNameW(process,0,path,&length) && !_wcsicmp(path,item.exePath.c_str()) &&
        IsProcessCritical(process,&critical) && !critical && current(item)) {
        const auto prompt=L"要结束「"+item.appName+L"」的进程吗？\n该进程的所有窗口都会关闭，未保存的内容将丢失。";
        const auto answer=MessageBoxW(owner,prompt.c_str(),L"结束任务",MB_ICONWARNING|MB_YESNO|MB_DEFBUTTON2);
        ok=answer==IDNO || (answer==IDYES && current(item) && TerminateProcess(process,1));
    }
    CloseHandle(process);
    return ok;
}

bool TaskStyle::Measure(MEASUREITEMSTRUCT& m) const {
    if (m.CtlType!=ODT_MENU || !m.itemID || m.itemID>=commands.size()) return false;
    const auto command=commands[m.itemID]->command;
    m.itemWidth=MulDiv(278,dpi,96);
    m.itemHeight=MulDiv(command==C::Heading?26:command==C::Separator?9:34,dpi,96);
    return true;
}

bool TaskStyle::Draw(DRAWITEMSTRUCT& m) const {
    if (m.CtlType!=ODT_MENU || !m.itemID || m.itemID>=commands.size()) return false;
    const auto& row=*commands[m.itemID];
    const auto kind=row.command;
    auto px=[&](int n){return MulDiv(n,dpi,96);};
    const auto dc=m.hDC;
    auto r=m.rcItem;
    const auto saved=SaveDC(dc);
    const bool hot=(m.itemState&ODS_SELECTED) && row.enabled;
    auto brush=static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
    SetDCBrushColor(dc,Background());
    FillRect(dc,&r,brush);
    SelectObject(dc,brush);
    SelectObject(dc,GetStockObject(NULL_PEN));
    SetBkMode(dc,TRANSPARENT);
    const int y=(r.top+r.bottom)/2;
    const bool heading=kind==C::Heading;
    const auto ink=dark?RGB(248,248,248):RGB(25,25,25);
    if (kind==C::Separator) {
        SetDCBrushColor(dc,dark?RGB(65,65,67):RGB(225,225,225));
        const RECT divider{r.left+px(8),y,r.right-px(8),y+1};
        FillRect(dc,&divider,brush);
    } else {
        if (hot) {
            SetDCBrushColor(dc,dark?RGB(62,62,65):RGB(232,232,234));
            RoundRect(dc,r.left+px(4),r.top+1,r.right-px(4),r.bottom-1,px(10),px(10));
        }
        if (row.checked) {
            SetDCBrushColor(dc,dark?RGB(117,206,247):RGB(0,104,190));
            RoundRect(dc,r.left+px(4),y-px(7),r.left+px(7),y+px(7),px(3),px(3));
        }
        if (!heading) {
            const int side=px(17),x=r.left+px(14);
            if (icon && (kind==C::Window || kind==C::Launch || kind==C::NewWindow))
                DrawIconEx(dc,x,y-side/2,icon,side,side,0,nullptr,DI_NORMAL);
            else actionIcon(dc,kind,x,y,side,hot && kind==C::EndTask?RGB(222,76,67):ink);
        }
        r.left+=px(heading?14:43);
        r.right-=px(14);
        SetTextColor(dc,heading?(dark?RGB(181,181,184):RGB(95,95,96)):ink);
        SelectObject(dc,fonts.Get(px(heading?12:14),false,false,false));
        DrawTextW(dc,row.label.c_str(),-1,&r,DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX|DT_END_ELLIPSIS);
    }
    RestoreDC(dc,saved);
    return true;
}
}
