#include "StageFixture.h"

namespace fixture {
using namespace lume;
struct Windows {
    std::vector<WindowItem> items;
    ~Windows() {for (const auto& w:items) if (w.processId==GetCurrentProcessId()) DestroyWindow(w.handle);}
    HWND add(const wchar_t* app,int x,int y,bool settings=false) {
        auto h=CreateWindowExW(settings?WS_EX_APPWINDOW:0,settings?settingsClass:L"STATIC",app,
                               WS_OVERLAPPEDWINDOW,x,y,316,224,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        require(h!=nullptr);
        ShowWindow(h,SW_SHOWNOACTIVATE);
        auto& w=items.emplace_back();
        w.handle=h;
        w.isSettings=settings;
        if (!settings) w.exePath=app;
        w.monitor=MonitorFromWindow(h,MONITOR_DEFAULTTONEAREST);
        w.threadId=GetWindowThreadProcessId(h,&w.processId);
        return h;
    }
    void refresh(StageManager& stage) {
        pump();
        for (auto& w:items) {
            w.isActive=w.handle==focus;
            w.isMinimized=IsIconic(w.handle)!=FALSE;
            w.stageParked=false;
        }
        stage.MarkParked(items,desktop);
    }
    void check(unsigned mask,std::source_location where=std::source_location::current()) {
        const auto end=GetTickCount64()+500;
        for (;;) {
            pump();
            unsigned visible{};
            for (unsigned i=0;i<items.size();++i) {
                require(IsWindowVisible(items[i].handle)!=FALSE,where);
                if (!IsIconic(items[i].handle)) visible|=1u<<i;
            }
            if (visible==mask) return;
            if (GetTickCount64()>=end) {
                std::fprintf(stderr,"实际窗口掩码 %x，预期 %x\n",visible,mask);
                require(false,where);
            }
            MsgWaitForMultipleObjects(0,nullptr,FALSE,5,QS_ALLINPUT);
        }
    }
};

void run() {
    Windows windows;
    const auto a=windows.add(L"editor.exe",32,52);
    const auto b=windows.add(L"EDITOR.EXE",372,52);
    const auto c=windows.add(L"viewer.exe",100,300);
    const auto manual=windows.add(L"editor.exe",72,100);
    remote=windows.add(L"another.exe",190,140);
    ShowWindow(manual,SW_SHOWMINNOACTIVE);
    focus=c;
    RECT left{},right{};
    require(GetWindowRect(a,&left) && GetWindowRect(b,&right));
    StageManager stage;
    auto& items=windows.items;
    windows.refresh(stage);
    StageManager::DesktopResults startup;
    require(!stage.Prepare(items,desktop,focus,startup));
    windows.check(0b10111);
    stage.SetEnabled(true);
    require(!stage.Prepare(items,desktop,a,startup));
    require(stage.Prepare(items,desktop,focus,startup) && startup.submitted==2);
    windows.check(0b10100);
    startup.Observe();
    require(!startup.Pending() && startup.confirmed==2 && !startup.unconfirmed && !startup.superseded);
    windows.refresh(stage);
    require(items[0].stageParked && items[1].stageParked && items[3].stageParked);
    // 启动后重新展开再手动最小化，回到程序坞，不能被同应用的切换带回前台。
    ShowWindow(manual,SW_SHOWNOACTIVATE);
    windows.refresh(stage);
    ShowWindow(manual,SW_SHOWMINNOACTIVE);
    windows.refresh(stage);
    require(!items[3].stageParked);
    auto choose=[&](int i) {
        windows.refresh(stage);
        stage.Select(items[i],items,desktop);
        focus=items[i].handle;
        ShowWindow(focus,SW_SHOWNOACTIVATE);
        windows.refresh(stage);
        stage.Focus(items,focus,desktop,foreground);
        windows.refresh(stage);
    };
    choose(0);
    windows.check(0b10001);
    RECT first{},second{};
    require(GetWindowRect(a,&first) && EqualRect(&left,&first) && items[1].stageParked);
    choose(1);
    windows.check(0b10010);
    require(GetWindowRect(b,&second) && EqualRect(&right,&second) && items[0].stageParked);
    choose(2);
    windows.check(0b10100);
    // 用户从程序坞还原手动最小化的第三扇窗口，两扇调度中的窗口必须留在侧栏。
    choose(3);
    windows.check(0b11000);
    require(items[0].stageParked && items[1].stageParked && !items[3].stageParked);
    ShowWindow(manual,SW_SHOWMINNOACTIVE);
    choose(1);
    windows.check(0b10010);
    require(items[0].stageParked && !items[1].stageParked && !items[3].stageParked);
    StageManager::DesktopResults clear;
    require(stage.ShowDesktop(items,desktop,clear));
    windows.check(0b10000);
    clear.Observe();
    require(clear.confirmed==1 && !clear.Pending());
    stage.SetEnabled(false);
    windows.check(0b10111);
    // 无调度时单独显示桌面，连续交还不应打开手动最小化的窗口。
    DesktopReveal reveal;
    focus=a;
    windows.refresh(stage);
    require(reveal.Toggle(items,desktop));
    windows.check(0b10000);
    require(reveal.Holds(items[0],desktop) && reveal.Holds(items[1],desktop));
    require(!reveal.Holds(items[3],desktop) && !reveal.Holds(items[0],GUID{23}));
    // 仍有未参与收起的可见窗口，不能影响再次点击归还。
    windows.refresh(stage);
    require(reveal.Toggle(items,desktop));
    windows.check(0b10111);
    windows.refresh(stage);
    require(reveal.Toggle(items,desktop));
    windows.check(0b10000);
    windows.refresh(stage);
    require(!reveal.Toggle(std::span(items).subspan(3,1),GUID{23}));
    windows.check(0b10000);
    reveal.Restore();
    reveal.Restore();
    windows.check(0b10111);
    // 撤销尚未处理的异步收起，不能在退出后又有窗口沉到底部。
    stage.SetEnabled(true);
    focus=c;
    windows.refresh(stage);
    StageManager::DesktopResults interrupted;
    require(stage.Prepare(items,desktop,focus,interrupted) && interrupted.submitted==2);
    stage.SetEnabled(false);
    windows.check(0b10111);
    // 原前台仍在等待异步收起时立刻退出，确保不会在退出后才执行最小化。
    stage.SetEnabled(true);
    focus=a;
    windows.refresh(stage);
    StageManager::DesktopResults rapid;
    require(stage.ShowDesktop(items,desktop,rapid) && rapid.submitted==3);
    focus=a;
    stage.SetEnabled(false);
    windows.check(0b10111);
    // 已经全部由用户最小化，没有本次记录，空白点击不能擅自“还原全部”。
    for (auto h:{a,b,c}) ShowWindow(h,SW_SHOWMINNOACTIVE);
    windows.refresh(stage);
    require(!reveal.Toggle(std::span(items).first(4),desktop));
    windows.check(0b10000);
}

void startupMinimized() {
    Windows windows;
    focus=windows.add(L"explorer.exe",32,52);
    const auto second=windows.add(L"explorer.exe",72,92);
    const auto third=windows.add(L"explorer.exe",102,122);
    remote=windows.add(L"remote.exe",190,140);
    const auto tool=windows.add(L"tool.exe",130,120);
    SetWindowLongPtrW(tool,GWL_EXSTYLE,WS_EX_TOOLWINDOW);
    for (const auto h:{second,third,remote,tool}) ShowWindow(h,SW_SHOWMINNOACTIVE);
    auto& items=windows.items;
    StageManager stage;
    StageManager::DesktopResults startup;
    auto prepare=[&] {
        stage.SetEnabled(true);
        windows.refresh(stage);
        require(stage.Prepare(items,desktop,focus,startup) && !startup.submitted && !startup.Pending());
        windows.refresh(stage);
        require(!items[0].stageParked && items[1].stageParked && items[2].stageParked &&
                !items[3].stageParked && !items[4].stageParked);
        stage.Focus(items,focus,desktop,foreground);
        windows.check(1);
    };
    prepare();
    stage.SetEnabled(false);
    windows.check(1);
    // 选择其中一个启动时已最小化的文件夹，其余仍然有侧栏入口。
    prepare();
    stage.Select(items[1],items,desktop);
    focus=second;
    ShowWindow(second,SW_SHOWNOACTIVATE);
    windows.refresh(stage);
    stage.Focus(items,focus,desktop,foreground);
    windows.check(0b00010);
    windows.refresh(stage);
    require(items[0].stageParked && !items[1].stageParked && items[2].stageParked);
    stage.SetEnabled(false);
    windows.check(0b00011);
    remote=nullptr;
}

void startupTimeout() {
    Windows windows;
    focus=windows.add(L"editor.exe",32,52);
    delayed=windows.add(L"viewer.exe",380,52);
    testTime=1000;
    StageManager stage;
    stage.SetEnabled(true);
    windows.refresh(stage);
    StageManager::DesktopResults startup;
    require(stage.Prepare(windows.items,desktop,focus,startup) && startup.submitted==1);
    auto ordinary=startup;
    testTime+=350;
    ordinary.Observe();
    startup.Observe(900);
    require(ordinary.unconfirmed==1 && !ordinary.Pending() && startup.Pending());
    auto timeout=startup;
    testTime+=549;
    startup.Observe(900);
    require(startup.Pending() && queued.size()==1);
    testTime+=1;
    timeout.Observe(900);
    require(timeout.unconfirmed==1 && !timeout.Pending());
    ShowWindow(delayed,queued.front());
    startup.Observe(900);
    require(startup.confirmed==1 && !startup.Pending());
    delayed=nullptr;
    queued.clear();
    testTime=0;
    stage.SetEnabled(false);
}

void systemCommands() {
    Windows windows;
    focus=windows.add(L"editor.exe",32,52);
    const auto elevated=windows.add(L"viewer.exe",380,52);
    const auto manual=windows.add(L"manual.exe",32,310);
    ShowWindow(manual,SW_SHOWMINNOACTIVE);
    SetWindowLongPtrW(elevated,GWL_EXSTYLE,WS_EX_APPWINDOW|WS_EX_NOREDIRECTIONBITMAP|WS_EX_WINDOWEDGE);
    auto& items=windows.items;
    StageManager stage;
    stage.SetEnabled(true);
    windows.refresh(stage);
    denied=elevated;
    // 模拟权限拒绝，备用系统命令交由隔离桌面的真实窗口处理。
    StageManager::DesktopResults startup;
    require(stage.Prepare(items,desktop,focus,startup) && startup.submitted==1);
    windows.check(1);
    startup.Observe();
    windows.refresh(stage);
    require(startup.confirmed==1 && !startup.Pending() && items[1].stageParked);
    stage.SetEnabled(false);
    windows.check(3);
    stage.SetEnabled(true);
    windows.refresh(stage);
    stage.Focus(items,focus,desktop,foreground);
    windows.check(1);
    windows.refresh(stage);
    require(items[1].isMinimized && items[1].stageParked && !items[2].stageParked);
    stage.SetEnabled(false);
    windows.check(3);
    // 快速点回要按同一消息队列逆转尚未送达的收起，不能遗留不可恢复的空卡片。
    stage.SetEnabled(true);
    windows.refresh(stage);
    stage.Focus(items,focus,desktop,foreground);
    require(stage.CancelPendingMinimize(items[1],desktop));
    windows.check(3);
    stage.SetEnabled(false);
    windows.check(3);
    DesktopReveal reveal;
    windows.refresh(stage);
    require(reveal.Toggle(items,desktop));
    windows.check(0);
    windows.refresh(stage);
    require(reveal.Toggle(items,desktop));
    windows.check(3);
    denied=nullptr;
}

void traySwitch() {
    remote=nullptr;
    testTime=100;
    Windows windows;
    const auto editor=windows.add(L"editor.exe",32,52);
    const auto assistant=windows.add(L"assistant.exe",72,92);
    auto& items=windows.items;
    StageManager stage;
    stage.SetEnabled(true);
    focus=editor;
    ShowWindow(assistant,SW_SHOWMINNOACTIVE);
    windows.refresh(stage);
    stage.Focus(items,focus,desktop,foreground);
    stage.BeginTraySwitch(items,desktop);
    // 托盘图标先弹出工具面板。主应用还没有真正接过焦点时不得收起前台。
    const auto popup=windows.add(L"popup.exe",190,140);
    SetWindowLongPtrW(popup,GWL_EXSTYLE,WS_EX_TOOLWINDOW);
    focus=popup;
    windows.refresh(stage);
    stage.Focus(items,focus,desktop,foreground);
    windows.check(0b101);
    // 主窗恢复时短暂置顶，原应用还在关闭临时界面，快照内容没有变化。
    ShowWindow(assistant,SW_SHOWNOACTIVATE);
    require(SetWindowPos(assistant,HWND_TOPMOST,0,0,0,0,SWP_NOACTIVATE|SWP_NOMOVE|SWP_NOSIZE)!=FALSE);
    EnableWindow(editor,FALSE);
    focus=assistant;
    windows.refresh(stage);
    stage.Focus(items,focus,desktop,foreground);
    windows.check(0b111);
    const auto later=windows.add(L"new.exe",160,180);
    EnableWindow(editor,TRUE);
    testTime+=320;
    windows.refresh(stage);
    stage.Focus(items,focus,desktop,foreground);
    windows.check(0b1110);
    windows.refresh(stage);
    require(items[0].stageParked && !items[1].stageParked && !IsIconic(later));
    // 不因后续快照重复执行本次操作。超过复核期，单独置顶的工具不成为调度目标。
    ShowWindow(editor,SW_SHOWNOACTIVATE);
    windows.refresh(stage);
    stage.Focus(items,focus,desktop,foreground);
    windows.check(0b1111);
    stage.SetEnabled(false);
    stage.SetEnabled(true);
    stage.BeginTraySwitch(items,desktop);
    testTime+=2000;
    windows.refresh(stage);
    stage.Focus(items,focus,desktop,foreground);
    windows.check(0b1111);
    // 同组应用、原本置顶和其他桌面的窗口不参与收起。
    focus=editor;
    windows.refresh(stage);
    stage.Join(items[0],items[1],desktop);
    require(stage.ManualGroup(items[0],desktop)!=0);
    require(stage.ManualGroup(items[0],desktop)==stage.ManualGroup(items[1],desktop));
    require(!stage.ManualGroup(items[2],desktop) && !stage.ManualGroup(items[0],GUID{}));
    stage.BeginTraySwitch(items,desktop);
    focus=assistant;
    remote=later;
    windows.refresh(stage);
    stage.Focus(items,focus,desktop,foreground);
    stage.Focus(items,focus,desktop,foreground);
    windows.check(0b1111);
    remote=nullptr;
    stage.Separate(items[1],desktop);
    require(!stage.ManualGroup(items[0],desktop) && !stage.ManualGroup(items[1],desktop));
    testTime=0;
}

void snapGroups() {
    testTime=10000;
    Windows windows;
    const auto left=windows.add(L"editor.exe",40,90);
    const auto right=windows.add(L"chat.exe",480,90);
    windows.add(L"editor.exe",130,150);
    const auto third=windows.add(L"other.exe",200,90);
    auto& items=windows.items;
    MONITORINFO info{sizeof(info)};
    require(GetMonitorInfoW(items[0].monitor,&info)!=FALSE);
    const auto work=info.rcWork;
    const LONG split=work.left+(work.right-work.left)*3/7;
    panes[left]={left,{work.left,work.top,split,work.bottom},true};
    panes[right]={right,{split,work.top,work.right,work.bottom},true};
    std::array<RECT,2> original{};
    for (int i=0;i<2;++i) {
        const auto h=items[i].handle;
        const auto& r=panes[h].frame;
        require(SetWindowPos(h,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,
                             SWP_NOZORDER|SWP_NOACTIVATE) && GetWindowRect(h,&original[i]));
    }
    StageManager stage;
    stage.SetEnabled(true);
    focus=left;
    windows.refresh(stage);
    StageManager::DesktopResults startup;
    require(stage.Prepare(items,desktop,focus,startup) && startup.submitted==2);
    windows.check(0b0011);
    const auto group=items[0].snapGroup;
    require(group && group==items[1].snapGroup && !items[2].snapGroup && !items[3].snapGroup);
    require(items[0].snapBounds[2]==split && items[1].snapBounds[0]==split);
    require(stage.Together(items[0],items[1],desktop) && !stage.Together(items[0],items[1],GUID{23}) &&
            !stage.Together(items[0],items[2],desktop));
    auto activate=[&](HWND target) {
        focus=target;
        ShowWindow(target,SW_SHOWNOACTIVATE);
        windows.refresh(stage);
        stage.Focus(items,focus,desktop,foreground);
        windows.refresh(stage);
        testTime+=400;
    };
    for (int n=0;n<20;++n) {
        activate(n%2?left:right);
        windows.check(0b0011);
        if (n%2) stage.BeginTraySwitch(items,desktop);
        activate(third);
        windows.check(0b1000);
        stage.EndTraySwitch();
        require(items[0].stageParked && items[1].stageParked && items[0].snapGroup==group &&
                items[1].snapGroup==group && !items[2].snapGroup);
        if (n%2) stage.Select(items[n%2],items,desktop);
        activate(n%2?right:left);
        windows.check(0b0011);
        windows.refresh(stage);
        for (int i=0;i<2;++i) {
            RECT actual{};
            require(GetWindowRect(items[i].handle,&actual) && EqualRect(&actual,&original[i]));
            require(items[i].snapGroup==group && !items[i].stageParked);
        }
    }
    panes[right].arranged=false;
    windows.refresh(stage);
    require(items[1].snapGroup==group);
    // 手动离开原位或最小化只退出分屏，不改变同程序其他窗口的手动状态。
    panes[right].frame.left+=120;
    windows.refresh(stage);
    require(!items[0].snapGroup && !items[1].snapGroup);
    panes[right].frame.left=split;
    panes[right].arranged=true;
    windows.refresh(stage);
    require(items[0].snapGroup && items[1].snapGroup);
    ShowWindow(right,SW_SHOWMINNOACTIVE);
    windows.refresh(stage);
    require(!items[0].snapGroup && !items[1].snapGroup && !items[1].stageParked);
    remote=right;
    ShowWindow(right,SW_SHOWNOACTIVATE);
    windows.refresh(stage);
    require(!items[0].snapGroup && !items[1].snapGroup);
    remote=nullptr;
    stage.SetEnabled(false);
    windows.check(0b1111);
    panes.clear();
    testTime=0;
}

// 同一个进程、相同标题与程序路径，只有实际窗口身份能区分两扇单窗和两组分屏。
void staleBrowserSnapshot() {
    Windows windows;
    focus=windows.add(L"chrome.exe",60,80);
    windows.add(L"chrome.exe",420,80);
    auto& items=windows.items;
    StageManager stage;
    stage.SetEnabled(true);
    windows.refresh(stage);
    // 进程号和句柄与旧快照相同，但线程已经变化。旧前台不应收起任何窗口，
    // 旧后台也不能替新窗口接收收起请求。使用最新快照后应仍然可以正常切换。
    auto old=items;
    ++old[0].threadId;
    require(items[0].Identity().Live() && !old[0].Identity().Live());
    stage.Focus(old,focus,desktop,foreground);
    windows.check(3);
    old=items;
    ++old[1].threadId;
    stage.Select(old[0],old,desktop);
    stage.Focus(old,focus,desktop,foreground);
    windows.check(3);
    stage.Select(items[0],items,desktop);
    stage.Focus(items,focus,desktop,foreground);
    windows.check(1);
    windows.refresh(stage);
    require(items[1].stageParked);
    old[1].isMinimized=true;
    stage.MarkParked(old,desktop);
    require(!old[1].stageParked);
    stage.SetEnabled(false);
    windows.check(3);
}

void browserWindows() {
    testTime=15000;
    Windows windows;
    for (int i=0;i<6;++i) windows.add(L"chrome.exe",90+40*i,80);
    auto& items=windows.items;
    MONITORINFO info{sizeof(info)};
    require(GetMonitorInfoW(items[0].monitor,&info)!=FALSE);
    const auto r=info.rcWork;
    const auto x=(r.left+r.right)/2;
    for (int i=0;i<4;++i) {
        const auto h=items[i].handle;
        panes[h]={h,i%2?RECT{x,r.top,r.right,r.bottom}:RECT{r.left,r.top,x,r.bottom},true};
    }
    StageManager stage;
    stage.SetEnabled(true);
    focus=items[0].handle;
    windows.refresh(stage);
    const auto first=items[0].snapGroup,second=items[2].snapGroup;
    auto verify=[&] {
        require(first && second && first!=second);
        for (int i=0;i<6;++i) {
            require(items[i].snapGroup==(i<2?first:i<4?second:0));
            require(items[i].stageParked==items[i].isMinimized);
        }
    };
    verify();
    // 另一组的右窗在枚举中先出现，仍不能顶替本组原来的右窗。
    std::swap(items[1],items[3]);
    windows.refresh(stage);
    std::swap(items[1],items[3]);
    verify();
    auto choose=[&](int index) {
        stage.Select(items[index],items,desktop);
        focus=items[index].handle;
        ShowWindow(focus,SW_SHOWNOACTIVATE);
        windows.refresh(stage);
        stage.Focus(items,focus,desktop,foreground);
        windows.check(index<2?3u:index<4?12u:1u<<index);
        windows.refresh(stage);
        verify();
        testTime+=17;
    };
    for (int round=0;round<12;++round)
        for (const auto i:{0,4,2,1,5,3,4,5}) choose(i);
    // 快照已记录最小化，核对收起记录前主窗口刚好完成还原。
    const auto left=items[0].handle,right=items[1].handle;
    focus=left;
    ShowWindow(left,SW_SHOWNOACTIVATE);
    stage.MarkParked(items,desktop);
    require(!items[0].isMinimized && !items[0].stageParked);
    verify();
    windows.refresh(stage);
    stage.Focus(items,focus,desktop,foreground);
    windows.check(3);
    windows.refresh(stage);
    verify();
    // 恢复时合成器曾返回多出一条隐形边框的矩形，原位上下浮动不能拆散分屏。
    const auto frame=panes[right].frame;
    panes[right].arranged=false;
    panes[right].frame.bottom+=7;
    windows.refresh(stage);
    verify();
    require(items[1].snapBounds[3]==frame.bottom);
    panes[right]={right,frame,true};
    // 一次窗口枚举缺少成员，但窗口仍存在且未换桌面；不可清掉归属。
    auto missing=items;
    missing.erase(missing.begin()+1);
    stage.MarkParked(missing,desktop);
    require(missing[0].snapGroup==first && missing[1].snapGroup==second);
    windows.refresh(stage);
    verify();
    auto unknown=items;
    stage.MarkParked(unknown,{});
    windows.refresh(stage);
    verify();
    // 旧组成员在桌面切换期间换了归属，不能按相同标题或同进程补回。
    remote=right;
    windows.refresh(stage);
    require(!items[0].snapGroup && !items[1].snapGroup && items[2].snapGroup==second);
    remote=nullptr;
    panes.clear();
    testTime=0;
}

void splitAfterClose() {
    Windows windows;
    for (int i=0;i<4;++i) windows.add(L"chrome.exe",80+i*30,65);
    auto& items=windows.items;
    MONITORINFO info{sizeof(info)};
    require(GetMonitorInfoW(items[0].monitor,&info)!=FALSE);
    const auto r=info.rcWork;
    const auto split=(r.left+r.right)/2;
    for (size_t i=0;i<items.size();++i) {
        const auto h=items[i].handle;
        panes[h]={h,i%2?RECT{split,r.top,r.right,r.bottom}:RECT{r.left,r.top,split,r.bottom},true};
    }
    StageManager stage;
    stage.SetEnabled(true);
    focus=items[0].handle;
    auto observe=[&] {
        windows.refresh(stage);
        stage.Focus(items,focus,desktop,foreground);
        windows.refresh(stage);
    };
    observe();
    windows.check(3);
    const auto group=items[0].snapGroup;
    require(group && items[2].snapGroup && group!=items[2].snapGroup);
    require(DestroyWindow(items.back().handle)!=FALSE);
    items.pop_back();
    windows.refresh(stage);
    require(!items[2].snapGroup && items[2].stageParked);
    // 单独的左半窗还保留系统贴靠标志，实际归属已从第二组变成独立窗口。
    stage.Select(items[2],items,desktop);
    focus=items[2].handle;
    ShowWindow(focus,SW_SHOWNOACTIVATE);
    observe();
    windows.check(4);
    require(!items[2].snapGroup && items[0].snapGroup==group && items[1].snapGroup==group);
    stage.Select(items[1],items,desktop);
    focus=items[1].handle;
    ShowWindow(focus,SW_SHOWNOACTIVATE);
    observe();
    windows.check(3);
    require(items[2].stageParked && !items[2].snapGroup);
    panes.clear();
}

void stalledPair() {
    testTime=20000;
    Windows windows;
    const auto left=windows.add(L"chrome.exe",50,50);
    const auto right=windows.add(L"chrome.exe",490,50);
    const auto other=windows.add(L"chrome.exe",200,100);
    auto& items=windows.items;
    MONITORINFO info{sizeof(info)};
    require(GetMonitorInfoW(items[0].monitor,&info)!=FALSE);
    const auto r=info.rcWork;
    const auto split=(r.left+r.right)/2;
    panes[left]={left,{r.left,r.top,split,r.bottom},true};
    panes[right]={right,{split,r.top,r.right,r.bottom},true};
    StageManager stage;
    stage.SetEnabled(true);
    auto observe=[&] {
        windows.refresh(stage);
        stage.Focus(items,focus,desktop,foreground);
        windows.refresh(stage);
    };
    focus=other;
    observe();
    windows.check(4);
    const auto group=items[0].snapGroup;
    require(group && items[1].snapGroup==group);
    // 点中左窗但它的还原消息尚未执行，用户立刻点回普通窗口。不得只还原半组。
    delayed=left;
    stage.Select(items[0],items,desktop);
    require(post(left,SW_RESTORE)!=FALSE);
    stage.RestoreSubmitted(items[0],desktop);
    stage.Select(items[2],items,desktop);
    observe();
    require(queued==std::vector<int>{SW_RESTORE,SW_SHOWMINNOACTIVE});
    for (const auto cmd:queued) ShowWindow(left,cmd);
    queued.clear();
    delayed=nullptr;
    testTime+=500;
    observe();
    windows.check(4);
    require(items[0].stageParked && items[1].stageParked && items[0].snapGroup==group);
    auto restore=[&] {
        delayed=right;
        stage.Select(items[0],items,desktop);
        focus=left;
        ShowWindow(left,SW_SHOWNOACTIVATE);
        observe();
        windows.check(1);
        require(queued==std::vector<int>{SW_SHOWNOACTIVATE});
        queued.clear(); // 系统接收消息，目标未响应。
        require(stage.SnapDelay()>0 && stage.SnapDelay()<=500);
        testTime+=stage.SnapDelay();
        observe();
        require(queued==std::vector<int>{SW_SHOWNOACTIVATE} && items[1].snapGroup==group);
        require(stage.SnapDelay()>0 && stage.SnapDelay()<=500);
    };
    restore();
    // 只补还原缺失的右窗，不抢主窗口焦点，也不展开第三扇同应用窗口。
    ShowWindow(right,queued.front());
    queued.clear();
    delayed=nullptr;
    observe();
    windows.check(3);
    require(!stage.SnapDelay() && items[1].snapGroup==group);
    focus=other;
    ShowWindow(other,SW_SHOWNOACTIVATE);
    observe();
    windows.check(4);
    restore();
    // 两次都未完成时不再重发，留下可独立点击的侧栏入口。
    queued.clear();
    testTime+=stage.SnapDelay();
    observe();
    require(queued.empty() && !items[1].snapGroup && !items[0].snapGroup &&
            items[1].isMinimized && items[1].stageParked);
    testTime+=600;
    observe();
    require(!stage.SnapDelay() && queued.empty());
    delayed=nullptr;
    panes.clear();
    testTime=0;
}

void pendingSnap() {
    Windows windows;
    auto& items=windows.items;
    const auto one=windows.add(L"one.exe",90,80);
    const auto two=windows.add(L"two.exe",480,80);
    MONITORINFO info{sizeof(info)};
    require(GetMonitorInfoW(items[0].monitor,&info)!=FALSE);
    const auto r=info.rcWork;
    const LONG split=(r.left+r.right)/2;
    for (bool finish:{true,false}) {
        StageManager stage;
        stage.SetEnabled(true);
        testTime=12000;
        ShowWindow(one,SW_SHOWNOACTIVATE);
        ShowWindow(two,SW_SHOWNOACTIVATE);
        focus=two;
        panes[one]={one,{r.left,r.top,split,r.bottom},true};
        panes[two]={two,{split,r.top,r.right,r.bottom},false};
        auto observe=[&] {
            windows.refresh(stage);
            stage.Focus(items,focus,desktop,foreground);
        };
        observe();
        windows.check(3);
        require(stage.SnapDelay()==280);
        testTime+=120;
        observe();
        require(stage.SnapDelay()==160);
        windows.check(3);
        panes[two].arranged=finish;
        if (!finish) testTime+=200;
        observe();
        require(!stage.SnapDelay());
        windows.check(finish?3:2);
        require(!!items[1].snapGroup==finish);
        stage.SetEnabled(false);
        windows.check(3);
    }
    {
        const auto three=windows.add(L"three.exe",340,90);
        StageManager stage;
        stage.SetEnabled(true);
        const auto first=r.left+(r.right-r.left)/3,second=r.right-(r.right-r.left)/3;
        panes[one]={one,{r.left,r.top,first,r.bottom},true};
        panes[two]={two,{first,r.top,second,r.bottom},true};
        focus=three;
        windows.refresh(stage);
        require(items[0].snapGroup && items[0].snapGroup==items[1].snapGroup && !items[2].snapGroup);
        stage.Focus(items,focus,desktop,foreground);
        require(stage.SnapDelay()==280);
        windows.check(7);
        testTime+=94;
        panes[three]={three,{second,r.top,r.right,r.bottom},true};
        windows.refresh(stage);
        stage.Focus(items,focus,desktop,foreground);
        require(!stage.SnapDelay() && items[0].snapGroup==items[1].snapGroup &&
                items[0].snapGroup==items[2].snapGroup && items[0].snapGroup);
        windows.check(7);
        // 将第三扇改贴在另一扇上面，原有三栏不再有效。
        panes[three].frame=panes[one].frame;
        windows.refresh(stage);
        require(items[2].snapGroup && items[2].snapGroup==items[1].snapGroup && !items[0].snapGroup);
    }
    panes.clear();
    testTime=0;
}

void rapidFolders() {
    remote=nullptr;
    testTime=100;
    Windows windows;
    const auto first=windows.add(L"explorer.exe",32,52);
    const auto slow=windows.add(L"explorer.exe",72,92);
    windows.add(L"explorer.exe",112,132);
    const auto manual=windows.add(L"explorer.exe",152,172);
    const auto other=windows.add(L"editor.exe",192,212);
    ShowWindow(manual,SW_SHOWMINNOACTIVE);
    focus=other;
    auto& items=windows.items;
    // 只有明确贴靠的三扇文件夹会一起切换。第四扇手动最小化的同程序窗口始终独立。
    MONITORINFO info{sizeof(info)};
    require(GetMonitorInfoW(items[0].monitor,&info)!=FALSE);
    const auto r=info.rcWork;
    for (int i=0;i<3;++i) {
        const auto h=items[i].handle;
        panes[h]={h,{r.left+(r.right-r.left)*i/3,r.top,r.left+(r.right-r.left)*(i+1)/3,r.bottom},true};
    }
    StageManager stage;
    stage.SetEnabled(true);
    auto refresh=[&] {
        windows.refresh(stage);
        require(items[3].isMinimized && !items[3].stageParked);
    };
    auto switchTo=[&](int i) {
        stage.Select(items[i],items,desktop);
        focus=items[i].handle;
        ShowWindow(focus,SW_SHOWNOACTIVATE);
        refresh();
        stage.Focus(items,focus,desktop,foreground);
        refresh();
    };
    refresh();
    // 枚举中途焦点离开又回到同一窗口。上次切换被打断，此次必须补齐余下成员。
    interruptAfter=first;
    stage.Focus(items,focus,desktop,foreground);
    interruptAfter=nullptr;
    focus=other;
    refresh();
    require(items[0].stageParked && !items[1].stageParked);
    stage.Focus(items,focus,desktop,foreground);
    windows.check(0b10000);
    refresh();
    delayed=slow;
    // 先还原整组，又立刻切到其他应用。慢窗口仍处于最初的最小化状态，
    // 并非已确认第二次收起。即使有多次反向操作，中间帧也不能吃掉最后一条命令。
    for (int count:{1,3,8}) {
        for (int i=0;i<count;++i) {
            switchTo(0);
            require(focus==first && items[1].isMinimized && items[1].stageParked);
            switchTo(4);
            require(focus==other && items[0].stageParked && items[1].stageParked && items[2].stageParked);
        }
        require(queued.size()==size_t(count)*2);
        for (int cmd:queued) {
            ShowWindow(slow,cmd);
            refresh();
            if (cmd==SW_SHOWMINNOACTIVE) require(items[1].isMinimized && items[1].stageParked);
        }
        queued.clear();
        windows.check(0b10000);
    }
    // 显示桌面也要抵消已投递的整组还原。两个事件被合并成一次快照时按最终状态结算。
    switchTo(0);
    StageManager::DesktopResults clear;
    require(stage.ShowDesktop(items,desktop,clear) && clear.submitted==3);
    require(queued==std::vector<int>{SW_SHOWNOACTIVATE,SW_SHOWMINNOACTIVE});
    for (int cmd:queued) ShowWindow(slow,cmd);
    queued.clear();
    windows.check(0);
    refresh();
    testTime+=600;
    refresh();
    require(items[1].stageParked);
    // 请求已由系统接受，但目标窗口未还原。保持侧栏入口，允许下一次显式选择重试。
    switchTo(0);
    require(queued==std::vector<int>{SW_SHOWNOACTIVATE});
    queued.clear();
    testTime+=600;
    require(items[1].isMinimized && items[1].stageParked);
    // 未收到新的系统事件时，用户点击仍须结算已经超时的请求。
    stage.Select(items[0],items,desktop);
    require(queued==std::vector<int>{SW_SHOWNOACTIVATE});
    delayed=nullptr;
    ShowWindow(slow,queued.front());
    queued.clear();
    refresh();
    require(!items[1].isMinimized && !items[1].stageParked);
    ShowWindow(slow,SW_SHOWMINNOACTIVE);
    refresh();
    require(items[1].isMinimized && !items[1].stageParked);
    stage.SetEnabled(false);
    windows.check(0b10101);
    panes.clear();
    testTime=0;
}

// 用另一个进程的真实窗口来回切换，验证同进程白名单不会影响普通应用的收起与归还。
int peerWindow() {
    wchar_t name[96]{};
    DWORD length{};
    if (!GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()),UOI_NAME,name,sizeof(name),&length) ||
        !std::wstring_view(name).starts_with(L"Lume.Test.Stage.")) return 2;
    const auto title=L"Lume.Peer."+std::to_wstring(GetCurrentProcessId());
    auto h=CreateWindowExW(WS_EX_APPWINDOW,L"STATIC",title.c_str(),WS_OVERLAPPEDWINDOW,
                           72,90,380,252,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    if (!h) return 3;
    ShowWindow(h,SW_SHOWNOACTIVATE);
    const auto end=GetTickCount64()+7000;
    while (IsWindow(h) && GetTickCount64()<end) {
        MsgWaitForMultipleObjects(0,nullptr,FALSE,25,QS_ALLINPUT);
        pump();
    }
    return IsWindow(h)?4:0;
}

struct Peer {
    PROCESS_INFORMATION process{};
    HWND window{};
    void start(std::wstring& name,Windows& windows) {
        wchar_t file[32768]{};
        require(GetModuleFileNameW(nullptr,file,32768)!=0);
        std::wstring cmd=L"\""+std::wstring(file)+L"\" --peer";
        STARTUPINFOW startup{sizeof(startup)};
        startup.lpDesktop=name.data();
        require(CreateProcessW(file,cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,
                               &startup,&process)!=FALSE);
        CloseHandle(process.hThread);
        const auto title=L"Lume.Peer."+std::to_wstring(process.dwProcessId);
        const auto end=GetTickCount64()+2500;
        do {
            window=FindWindowW(L"STATIC",title.c_str());
            DWORD pid{};
            if (window && IsWindowVisible(window) && GetWindowThreadProcessId(window,&pid) && pid==process.dwProcessId) {
                auto& item=windows.items.emplace_back();
                item.handle=window;
                item.processId=pid;
                item.monitor=MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST);
                require(item.monitor==windows.items.front().monitor);
                return;
            }
        } while (GetTickCount64()<end && WaitForSingleObject(process.hProcess,10)==WAIT_TIMEOUT);
        require(false);
    }
    ~Peer() {
        if (!process.hProcess) return;
        DWORD pid{};
        if (window && GetWindowThreadProcessId(window,&pid) && pid==process.dwProcessId)
            PostMessageW(window,WM_CLOSE,0,0);
        WaitForSingleObject(process.hProcess,1000);
        CloseHandle(process.hProcess);
    }
};

void settingsLifecycle(std::wstring& name) {
    sameProcess=true;
    remote=nullptr;
    WNDCLASSW wc{};
    wc.hInstance=GetModuleHandleW(nullptr);
    wc.lpfnWndProc=DefWindowProcW;
    wc.lpszClassName=settingsClass;
    require(RegisterClassW(&wc)!=0);
    Windows windows;
    focus=windows.add(L"微光设置",42,42,true);
    const auto panel=windows.add(L"控制中心",374,42);
    // 即使其他面板误用了独立应用样式，也不能参与窗口管理。
    SetWindowLongPtrW(panel,GWL_EXSTYLE,GetWindowLongPtrW(panel,GWL_EXSTYLE)|WS_EX_APPWINDOW);
    require(IsSettingsWindow(focus) && !IsSettingsWindow(panel));
    StageManager stage;
    stage.SetEnabled(true);
    windows.refresh(stage);
    StageManager::DesktopResults parked;
    require(stage.ShowDesktop(windows.items,desktop,parked) && parked.submitted==1);
    windows.check(0b10);
    windows.refresh(stage);
    require(windows.items[0].stageParked && !windows.items[1].stageParked);
    stage.SetEnabled(false);
    windows.check(0b11);
    DesktopReveal reveal;
    focus=windows.items[0].handle;
    windows.refresh(stage);
    require(reveal.Toggle(windows.items,desktop));
    windows.check(0b10);
    reveal.Restore();
    windows.check(0b11);

    Peer peer;
    peer.start(name,windows);
    const auto settings=windows.items.front().handle;
    stage.SetEnabled(true);
    focus=settings;
    windows.refresh(stage);
    stage.Focus(windows.items,focus,desktop,foreground);
    windows.check(0b011);
    windows.refresh(stage);
    require(windows.items[2].stageParked && !windows.items[0].stageParked);
    stage.Select(windows.items[2],windows.items,desktop);
    require(ShowWindowAsync(peer.window,SW_SHOWNOACTIVATE)!=FALSE);
    windows.check(0b111);
    focus=peer.window;
    windows.refresh(stage);
    stage.Focus(windows.items,focus,desktop,foreground);
    windows.check(0b110);
    windows.refresh(stage);
    require(windows.items[0].stageParked && !windows.items[1].stageParked);
    stage.Select(windows.items[0],windows.items,desktop);
    ShowWindow(settings,SW_RESTORE);
    focus=settings;
    windows.refresh(stage);
    stage.Focus(windows.items,focus,desktop,foreground);
    windows.check(0b011);
    windows.refresh(stage);
    require(!windows.items[0].stageParked && windows.items[2].stageParked);
    stage.SetEnabled(false);
    windows.check(0b111);
    sameProcess=false;
}

void floatingAndHiddenExcluded() {
    sameProcess=false;
    remote=nullptr;
    Windows windows;
    const auto editor=windows.add(L"editor.exe",32,52);
    const auto viewer=windows.add(L"viewer.exe",380,52);
    auto addCustom=[&](const wchar_t* name,DWORD exStyle,DWORD style,int x,int y,int w,int h) {
        auto hwnd=CreateWindowExW(exStyle,L"STATIC",name,style,x,y,w,h,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        require(hwnd!=nullptr);
        ShowWindow(hwnd,SW_SHOWNOACTIVATE);
        auto& item=windows.items.emplace_back();
        item.handle=hwnd;
        item.exePath=name;
        item.monitor=MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST);
        item.threadId=GetWindowThreadProcessId(hwnd,&item.processId);
        return hwnd;
    };
    // 1. 无标题无边框的悬浮录屏条（带 WS_MINIMIZEBOX 但未声明应用窗）
    const auto recorderBar=addCustom(L"recorder.exe",0,WS_POPUP|WS_MINIMIZEBOX,520,420,180,44);
    // 2. 穿透透明覆盖层（如录屏选区框）
    const auto overlay=addCustom(L"overlay.exe",WS_EX_LAYERED|WS_EX_TRANSPARENT,WS_OVERLAPPEDWINDOW,40,40,300,200);
    require(SetLayeredWindowAttributes(overlay,0,255,LWA_ALPHA)!=FALSE);
    // 3. 完全透明的分层辅助窗（alpha == 0）
    const auto invisible=addCustom(L"helper.exe",WS_EX_LAYERED,WS_OVERLAPPEDWINDOW,80,80,260,180);
    require(SetLayeredWindowAttributes(invisible,0,0,LWA_ALPHA)!=FALSE);
    // 4. DWM 遮蔽窗
    const auto cloaked=addCustom(L"cloaked.exe",0,WS_OVERLAPPEDWINDOW,120,120,260,180);
    const BOOL cloak=TRUE;
    const bool cloakSupported=SUCCEEDED(DwmSetWindowAttribute(cloaked,DWMWA_CLOAK,&cloak,sizeof(cloak)));

    StageManager stage;
    stage.SetEnabled(true);
    focus=editor;
    windows.refresh(stage);
    stage.Focus(windows.items,focus,desktop,foreground);
    // viewer 应被收起，4 个辅助/浮窗不参与台前调度也不应被误收起。
    windows.check(0b111101);

    // 当录屏条、透明覆盖层、全透明辅助窗或遮蔽窗短暂获得焦点时，前台 editor 必须保留在台前！
    for (HWND transient:{recorderBar,overlay,invisible,cloaked}) {
        if (transient==cloaked && !cloakSupported) continue;
        focus=transient;
        windows.refresh(stage);
        stage.Focus(windows.items,focus,desktop,foreground);
        windows.check(0b111101);
        require(!IsIconic(editor));
    }

    // 切回正常应用 viewer 时，editor 正常收起；主动点击桌面 ParkDesktop 仍可收起 viewer。
    ShowWindow(viewer,SW_SHOWNOACTIVATE);
    focus=viewer;
    windows.refresh(stage);
    stage.Focus(windows.items,focus,desktop,foreground);
    windows.check(0b111110);

    HWND fakeDesktop=CreateWindowExW(0,L"STATIC",L"Desktop",WS_POPUP,0,0,10,10,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    require(fakeDesktop!=nullptr);
    focus=fakeDesktop;
    windows.refresh(stage);
    StageManager::DesktopResults results;
    require(stage.ParkDesktop(windows.items,windows.items[1].monitor,desktop,fakeDesktop,foreground,&results));
    windows.check(0b111100);
    DestroyWindow(fakeDesktop);
    stage.SetEnabled(false);
}
}
int main(int argc,char** argv) {
    if (argc==2 && std::string_view(argv[1])=="--peer") return fixture::peerWindow();
    auto name=L"Lume.Test.Stage."+std::to_wstring(GetCurrentProcessId());
    const auto previous=GetThreadDesktop(GetCurrentThreadId());
    const auto desktop=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
    if (!desktop || !SetThreadDesktop(desktop)) return 77;
    int code{};
    try {
        fixture::staleBrowserSnapshot();fixture::browserWindows();fixture::stalledPair();fixture::splitAfterClose();
        fixture::run();fixture::startupMinimized();fixture::startupTimeout();fixture::systemCommands();fixture::traySwitch();fixture::rapidFolders();
        fixture::snapGroups();fixture::pendingSnap();fixture::settingsLifecycle(name);fixture::floatingAndHiddenExcluded();
    }
    catch (const std::exception& e) {std::fprintf(stderr,"%s\n",e.what());code=1;}
    SetThreadDesktop(previous);
    CloseDesktop(desktop);
    if (!code) std::puts("已验证多文件夹切换、分屏识别与整组还原、单选、手动最小化、虚拟桌面隔离、设置跨进程切换及退出撤销。");
    return code;
}
