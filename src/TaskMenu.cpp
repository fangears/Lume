#include "TaskMenu.h"
#include <algorithm>
#include <shlwapi.h>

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
    return app.handle && app.processId && app.processId!=GetCurrentProcessId() &&
        GetWindowThreadProcessId(app.handle,&pid) && pid==app.processId && IsWindowVisible(app.handle) &&
        app.handle==GetAncestor(app.handle,GA_ROOT) && app.handle!=GetShellWindow();
}
const wchar_t* symbol(C command) {
    switch (command) {
    case C::Pin: return L"\xe718";
    case C::Unpin: return L"\xe77a";
    case C::PrivateWindow: return L"\xe72e";
    case C::CloseAll: case C::CloseWindow: return L"\xe8bb";
    case C::EndTask: return L"\xe733";
    case C::Minimize: return L"\xe921";
    case C::Reveal: return L"\xe838";
    default: return L"\xe737";
    }
}
}

WindowItem TaskItem(const Model& m,const Button& b) {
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

std::vector<Entry> TaskRows(const Model& m,const Button& b,const WindowItem& item) {
    std::vector<Entry> rows;
    const auto target=DockTarget::From(item);
    const auto members=item.handle?m.DockMembers(b.index):std::vector<int>{};
    auto section=[&](const wchar_t* name) {
        if (!rows.empty()) rows.push_back({C::Separator,{},0,false,false});
        rows.push_back({C::Heading,name,0,false,false});
    };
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
    if (m.Pinned(b.dockSlot)) rows.push_back({C::Unpin,L"从程序坞取消固定",b.dockSlot});
    else if (m.CanPin(b.dockSlot)) rows.push_back({C::Pin,L"固定到程序坞",b.dockSlot});
    if (!item.exePath.empty()) rows.push_back({C::Reveal,L"打开文件所在位置"});
    if (item.handle) {
        if (!systemHost(item)) rows.push_back({C::EndTask,L"结束任务…"});
        rows.push_back({C::CloseWindow,L"关闭窗口",b.index});
        if (members.size()>1) rows.push_back({C::CloseAll,L"关闭所有窗口"});
    }
    return rows;
}

bool CloseTask(const WindowItem& item) {
    return current(item) && PostMessageW(item.handle,WM_CLOSE,0,0);
}

bool EndTask(HWND owner,const WindowItem& item) {
    if (!current(item) || systemHost(item)) return false;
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
        Rectangle(dc,r.left+px(8),y,r.right-px(8),y+std::max(1,px(1)));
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
            else {
                RECT glyph{x,r.top,x+side,r.bottom};
                SelectObject(dc,fonts.Get(px(15),false,true,false));
                SetTextColor(dc,hot && kind==C::EndTask?RGB(222,76,67):ink);
                DrawTextW(dc,symbol(kind),-1,&glyph,DT_SINGLELINE|DT_CENTER|DT_VCENTER|DT_NOPREFIX);
            }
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
