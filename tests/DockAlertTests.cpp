#include "Services/DockAlertService.h"
#include "src/Model.h"
#include "src/Messages.h"
#include <winsqlite/winsqlite3.h>
#include <bit>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <stdexcept>

namespace {
using namespace lume;
using namespace std::chrono_literals;
using Alerts=DockAlertService;
constexpr Alerts::Time start{};
#define CHECK(test) do { if (!(test)) throw std::runtime_error( \
    "dock alerts " + std::to_string(__LINE__) + " " #test); } while (false)

WindowItem App(unsigned n) {
    WindowItem w;
    w.processId=100001+n*4;
    w.threadId=w.processId+1;
    w.handle=reinterpret_cast<HWND>(UINT_PTR(n));
    w.exePath=L"C:\\Demo\\App"+std::to_wstring(n)+L".exe";
    return w;
}

Button& Find(Layout& dock,Action action,int index) {
    auto it=std::ranges::find_if(dock.buttons,[&](const auto& b){return b.action==action && b.index==index;});
    CHECK(it!=dock.buttons.end());
    return *it;
}

void Pulses() {
    CHECK(Alerts::Bounce(-.1)==0 && Alerts::Bounce(0)==0);
    CHECK(std::abs(Alerts::Bounce(.17)-15.)<.001);
    CHECK(Alerts::Bounce(.37)==0);
    CHECK(std::abs(Alerts::Bounce(.52)-8.5)<.001);
    CHECK(Alerts::Bounce(.64)==0 && Alerts::Bounce(5.)==0);
    for (int i=0;i<=1000;++i) {
        const auto offset=Alerts::Bounce(i*.001);
        CHECK(offset>=0. && offset<=15.);
    }
    Model m;
    auto a=App(1);
    m.SetWindows({a});
    auto dock=m.Dock();
    auto& b=Find(dock,Action::Switch,0);
    Alerts alerts;
    CHECK(alerts.Shell(m,HSHELL_FLASH,{a},{},start));
    for (int i=0;i<3;++i) {
        auto now=start+i*4s;
        CHECK(alerts.Apply(m,dock,now+170ms,true).moving && b.bounce64==960 && b.alert);
        CHECK(alerts.Apply(m,dock,now+520ms,true).moving && b.bounce64==544);
        const auto frame=alerts.Apply(m,dock,now+640ms,true);
        CHECK(!frame.moving && !b.bounce64 && !b.bouncing && b.alert);
        CHECK(frame.wake==(i<2?now+4s:Alerts::Time{}));
    }
    CHECK(!alerts.Apply(m,dock,start+12s,true).moving && b.alert);
    CHECK(alerts.Shell(m,HSHELL_FLASH,{a},{},start+15s));
    const auto frame=alerts.Apply(m,dock,start+15170ms,false);
    CHECK(b.alert && !b.bounce64 && !frame.moving && frame.wake==Alerts::Time{});
    CHECK(!alerts.Apply(m,dock,start+19170ms,true).moving);
    CHECK(alerts.Click(m,b));
    CHECK(alerts.Apply(m,dock,start+20s,true).changed && !b.alert);
}

void ShellEvents() {
    Model m;
    auto a=App(1),sibling=App(2),other=App(3),tool=App(4);
    sibling.exePath=a.exePath;
    sibling.isMinimized=true;
    sibling.previewSize={800,600};
    m.SetWindows({a,sibling,other});
    auto dock=m.Dock();
    auto& preview=Find(dock,Action::RestoreWindow,1);
    auto& first=Find(dock,Action::Switch,0);
    Alerts alerts;
    CHECK(!alerts.Shell(m,HSHELL_FLASH,{},{},start));
    auto own=a;
    own.processId=GetCurrentProcessId();
    CHECK(!alerts.Shell(m,HSHELL_FLASH,{own},{},start));
    CHECK(!alerts.Shell(m,HSHELL_FLASH,{a},{a},start));
    CHECK(!alerts.Shell(m,HSHELL_FLASH,{a},{tool,a.handle},start));
    CHECK(!alerts.Shell(m,HSHELL_FLASH,{tool,a.handle},{a},start));
    CHECK(!alerts.Shell(m,HSHELL_FLASH,{a},{sibling},start));
    CHECK(alerts.Shell(m,HSHELL_FLASH,{sibling},{other},start));
    CHECK(!alerts.Shell(m,HSHELL_FLASH,{a},{other},start+120ms));
    CHECK(alerts.Apply(m,dock,start+170ms,true).moving);
    CHECK(preview.alert && preview.bounce64==960 && !first.alert);
    CHECK(alerts.Shell(m,HSHELL_RUDEAPPACTIVATED,{a},{},start+1s));
    CHECK(!alerts.Apply(m,dock,start+1s,true).moving && !preview.alert);
    CHECK(alerts.Shell(m,HSHELL_FLASH,{tool,sibling.handle},{},start+2s));
    CHECK(alerts.Shell(m,HSHELL_WINDOWACTIVATED,{tool,nullptr,sibling.handle},{},start+3s));
    tool.exePath=a.exePath;
    CHECK(alerts.Shell(m,HSHELL_FLASH,{tool},{},start+4s));
    CHECK(!alerts.Shell(m,HSHELL_FLASH,{tool},{},start+6499ms));
    CHECK(!alerts.Shell(m,HSHELL_FLASH,{tool},{},start+6500ms));
    CHECK(alerts.Shell(m,HSHELL_FLASH,{tool},{},start+9s));
    CHECK(alerts.Apply(m,dock,start+9170ms,true).moving && first.alert);
    a.processId+=40;
    m.SetWindows({a,sibling,other});
    alerts.Reconcile(m);
    CHECK(!alerts.Apply(m,dock,start+10s,true).moving && !first.alert);
}

void KnownFolders() {
    wchar_t folder[MAX_PATH]{};
    const auto length=GetSystemDirectoryW(folder,MAX_PATH);
    CHECK(length && length<std::size(folder));
    const auto path=std::wstring(folder)+LR"(\WindowsPowerShell\v1.0\powershell.exe)";
    constexpr auto backslash=LR"({1AC14E77-02E7-4E5D-B744-2EB1AE5198B7}\WindowsPowerShell\v1.0\powershell.exe)";
    constexpr auto slash=L"{1ac14e77-02e7-4e5d-b744-2eb1ae5198b7}/WindowsPowerShell/v1.0/PowerShell.EXE";
    CHECK(Alerts::Matches(backslash,{},path));
    CHECK(Alerts::Matches(slash,{},path));
    CHECK(!Alerts::Matches(slash,{},L"C:\\Elsewhere\\powershell.exe"));
    CHECK(!Alerts::Matches(L"{00000000-0000-0000-0000-000000000000}/powershell.exe",{},path));
    CHECK(!Alerts::Matches(L"{XXXXXXXX-02E7-4E5D-B744-2EB1AE5198B7}/powershell.exe",{},path));

    Model m;
    CHECK(m.AddPin({path,{},L"终端"}));
    auto layout=m.Dock();
    Alerts alerts;
    CHECK(!alerts.Observe(m,{}, {},start));
    CHECK(alerts.Observe(m,{{slash,{10,0}}},{},start+1s));
    CHECK(alerts.Apply(m,layout,start+1170ms,true).moving && Find(layout,Action::LaunchPin,0).alert);
}

void BadgeChanges() {
    Model m;
    auto a=App(1);
    m.SetWindows({a});
    auto layout=m.Dock();
    auto& button=Find(layout,Action::Switch,0);
    Alerts alerts;
    Alerts::Snapshot rows{{L"App1.exe",{100,10}}};
    CHECK(alerts.Observe(m,rows,{},start));
    const auto silent=alerts.Apply(m,layout,start+170ms,true);
    CHECK(button.alert && !button.bounce64 && !silent.moving && silent.wake==Alerts::Time{});
    // 启动时的静默角标不能占用冷却时间。
    rows[L"APP1.EXE"].badge=11;
    CHECK(alerts.Observe(m,rows,{},start+200ms));
    CHECK(alerts.Apply(m,layout,start+370ms,true).moving && button.bounce64==960);
    rows.begin()->second.badge=0;
    CHECK(alerts.Observe(m,rows,{},start+400ms));
    const auto cleared=alerts.Apply(m,layout,start+400ms,true);
    CHECK(!button.alert && !button.bounce64 && !cleared.moving && cleared.wake==Alerts::Time{});
    rows.begin()->second.badge=12;
    CHECK(alerts.Observe(m,rows,{},start+1s));
    CHECK(alerts.Apply(m,layout,start+1170ms,true).moving && button.alert);
    CHECK(alerts.Observe(m,{}, {},start+2s));
    CHECK(!alerts.Apply(m,layout,start+2s,true).moving && !button.alert);

    // 同一应用可能有多个通知标识，移除其中一个角标仍要保留另一个。
    rows[a.exePath]={0,13};
    CHECK(alerts.Observe(m,rows,{},start+3s));
    rows.erase(a.exePath);
    CHECK(!alerts.Observe(m,rows,{},start+4s));
    alerts.Apply(m,layout,start+4s,true);
    CHECK(button.alert);
    CHECK(alerts.Observe(m,{}, {},start+5s));
    // 闪烁或新消息在角标跳跃的防抖期内到达，也必须独立保留。
    for (bool flash:{false,true}) {
        Alerts overlap;
        CHECK(!overlap.Observe(m,{}, {},start));
        auto current=rows;
        CHECK(overlap.Observe(m,current,{},start+1s));
        if (flash) CHECK(!overlap.Shell(m,HSHELL_FLASH,{a},{},start+1100ms));
        else {
            current.begin()->second.toast=101;
            CHECK(!overlap.Observe(m,current,{},start+1100ms));
        }
        CHECK(!overlap.Observe(m,{}, {},start+1150ms));
        CHECK(overlap.Apply(m,layout,start+1170ms,true).moving && button.alert);
        CHECK(overlap.Click(m,button));
        CHECK(!overlap.Apply(m,layout,start+1200ms,true).moving && !button.alert);
    }
    Alerts early;
    CHECK(early.Shell(m,HSHELL_FLASH,{a},{},start));
    CHECK(!early.Observe(m,rows,{},start+50ms));
    CHECK(!early.Observe(m,{}, {},start+100ms));
    CHECK(early.Apply(m,layout,start+170ms,true).moving && button.bounce64==960);
}

void LateBadges() {
    auto app=App(1);
    for (bool pinned:{false,true}) {
        Model m;
        Alerts alerts;
        Alerts::Snapshot rows{{L"App1.exe",{0,20}}};
        CHECK(!alerts.Observe(m,rows,{},start));
        if (pinned) CHECK(m.AddPin({app.exePath,{},L"常驻"}));
        else m.SetWindows({app});
        alerts.Reconcile(m);
        auto dock=m.Dock();
        auto& b=Find(dock,pinned?Action::LaunchPin:Action::Switch,0);
        CHECK(!alerts.Apply(m,dock,start+1s,true).moving && b.alert);
        CHECK(alerts.Click(m,b));
        alerts.Reconcile(m);
        CHECK(!alerts.Observe(m,rows,{},start+2s));
        alerts.Apply(m,dock,start+2s,true);
        CHECK(!b.alert);
    }
    Model m;
    Alerts alerts;
    CHECK(!alerts.Observe(m,{{L"App1.exe",{0,20}},{L"App2.exe",{0,21,1}}},{},start));
    app.isActive=true;
    m.SetWindows({app,App(2)});
    alerts.Reconcile(m);
    app.isActive=false;
    m.SetWindows({app,App(2)});
    alerts.Reconcile(m);
    auto dock=m.Dock();
    alerts.Apply(m,dock,start+1s,true);
    CHECK(!Find(dock,Action::Switch,0).alert && !Find(dock,Action::Switch,1).alert);

    Alerts clock;
    Alerts::Snapshot history{{L"App1.exe",{999999,0}},{L"App2.exe",{50,0}}};
    CHECK(!clock.Observe(m,history,{},start));
    history[L"App2.exe"].toast=51;
    CHECK(clock.Observe(m,history,{},start+1s));
    CHECK(clock.Apply(m,dock,start+1170ms,true).moving && Find(dock,Action::Switch,1).alert);
}

void Notifications() {
    CHECK(Alerts::Badge(R"(<badge value="1"/>)"));
    CHECK(Alerts::Badge("<?xml version='1.0'?><badge version='1' value = 'alert'/>"));
    for (auto invalid:{"","<badge value=''/>","<badge value='none'/>","<badge value='0'/>","<badge value=' None '/>",
                       "<badge xvalue='3'/>","<badge value='1", "<toast value='1'/>"})
        CHECK(!Alerts::Badge(invalid));
    CHECK(Alerts::Matches(L"Foo!APP",L"foo!App",{}));
    CHECK(Alerts::Matches(L"app1.EXE",{},L"C:\\Demo\\App1.exe"));
    CHECK(Alerts::Matches(L"\"C:/DEMO/App1.EXE\"",{},L"C:\\Demo\\App1.exe"));
    CHECK(!Alerts::Matches(L"D:\\Demo\\App1.exe",{},L"C:\\Demo\\App1.exe"));
    Model m;
    CHECK(m.AddPin({L"C:\\Demo\\App2.exe",{},L"常驻"}));
    auto a=App(1),other=App(3);
    a.appId=L"Demo!App";
    m.SetWindows({a,other});
    Alerts alerts;
    auto dock=m.Dock();
    auto& pin=Find(dock,Action::LaunchPin,0);
    auto& b=Find(dock,Action::Switch,0);
    Alerts::Snapshot history{{L"demo!app",{100,0}},{L"APP2.EXE",{80,41}}};
    CHECK(alerts.Observe(m,history,{},start));
    alerts.Apply(m,dock,start,true);
    CHECK(!b.alert && pin.alert);
    CHECK(alerts.Click(m,pin));
    CHECK(!alerts.Observe(m,history,{},start+5s));
    CHECK(!alerts.Observe(m,{}, {},start+6s));
    CHECK(!alerts.Observe(m,{{L"Demo!App",{99,0}}},{},start+7s));
    history[L"Demo!App"].toast=101;
    CHECK(!alerts.Observe(m,history,{a},start+8s));
    CHECK(!alerts.Observe(m,history,{},start+9s));
    history[L"Demo!App"].toast=102;
    CHECK(alerts.Observe(m,history,{},start+10s));
    alerts.Apply(m,dock,start+10s,true);
    CHECK(b.alert && !pin.alert);
    CHECK(alerts.Click(m,b));
    history[L"Demo!App"].toast=103; // 早于用户点击时间的迟到记录
    CHECK(!alerts.Observe(m,history,{},start+15s));
    CHECK(!alerts.Apply(m,dock,start+15s,true).moving && !b.alert);
    Alerts pins;
    CHECK(pins.Shell(m,HSHELL_FLASH,{App(2)},{},start));
    m.SetWindows({a,App(2)});
    pins.Reconcile(m);
    auto bound=m.Dock();
    pins.Apply(m,bound,start,true);
    CHECK(Find(bound,Action::Switch,1).alert);
    m.SetWindows({a});
    pins.Reconcile(m);
    auto closed=m.Dock();
    pins.Apply(m,closed,start+1s,true);
    CHECK(!Find(closed,Action::LaunchPin,0).alert);
}

// 临时目录只对本测试进程可见。用系统 SQLite 创建模拟记录，生产读取路径仍严格只读。
void DatabaseEvents() {
    namespace fs=std::filesystem;
    struct Fixture {
        fs::path root=fs::current_path()/(L"alert-test-"+std::to_wstring(GetCurrentProcessId()));
        HMODULE module=LoadLibraryExW(L"winsqlite3.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        HWND board=CreateWindowExW(0,L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,nullptr,nullptr);
        sqlite3* db{};
        decltype(&sqlite3_close) close{};
        bool created{};
        ~Fixture() {
            if (db) close(db);
            if (module) FreeLibrary(module);
            if (board) DestroyWindow(board);
            std::error_code ignored;
            if (created) fs::remove_all(root,ignored);
        }
    } fixture;
    if (!fixture.module) return;
    const auto open=std::bit_cast<decltype(&sqlite3_open16)>(GetProcAddress(fixture.module,"sqlite3_open16"));
    const auto exec=std::bit_cast<decltype(&sqlite3_exec)>(GetProcAddress(fixture.module,"sqlite3_exec"));
    fixture.close=std::bit_cast<decltype(fixture.close)>(GetProcAddress(fixture.module,"sqlite3_close"));
    CHECK(open && exec && fixture.close && fixture.board);
    fixture.created=fs::create_directory(fixture.root);
    CHECK(fixture.created);
    const auto dir=fixture.root/L"Microsoft"/L"Windows"/L"Notifications";
    CHECK(fs::create_directories(dir));
    CHECK(open((dir/L"wpndatabase.db").c_str(),&fixture.db)==SQLITE_OK);
    auto write=[&](const char* sql){CHECK(exec(fixture.db,sql,nullptr,nullptr,nullptr)==SQLITE_OK);};
    write("PRAGMA journal_mode=WAL;"
          "CREATE TABLE NotificationHandler(RecordId INTEGER, PrimaryId TEXT);"
          "CREATE TABLE Notification(HandlerId INTEGER,Type TEXT,ArrivalTime INTEGER,Payload BLOB,ExpiryTime INTEGER);"
          "INSERT INTO NotificationHandler VALUES(1,'App1.exe'),(2,'App2.exe'),(3,'App3.exe');"
          "INSERT INTO Notification VALUES(1,'toast',10,NULL,NULL),(1,'badge',11,'<badge value=\"2\"/>',20),"
          "(2,'badge',12,'<badge value=\"alert\"/>',NULL);");
    Model m;
    m.SetWindows({App(1),App(2),App(3)});
    auto layout=m.Dock();
    Alerts alerts;
    wchar_t prior[32768]{};
    const auto n=GetEnvironmentVariableW(L"LOCALAPPDATA",prior,DWORD(std::size(prior)));
    CHECK(n<std::size(prior));
    CHECK(SetEnvironmentVariableW(L"LOCALAPPDATA",fixture.root.c_str()));
    alerts.Start(fixture.board);
    CHECK(SetEnvironmentVariableW(L"LOCALAPPDATA",n?prior:nullptr));
    auto receive=[&](Alerts::Time now,bool watch=true) {
        const auto deadline=GetTickCount64()+4000;
        while (GetTickCount64()<deadline) {
            MSG msg{};
            if (PeekMessageW(&msg,fixture.board,dockAlertChanged,dockAlertChanged,PM_REMOVE)) {
                if (msg.wParam) return alerts.Receive(m,now);
                if (watch) alerts.Refresh();
            } else MsgWaitForMultipleObjects(0,nullptr,FALSE,30,QS_POSTMESSAGE);
        }
        throw std::runtime_error("notification scan timed out");
    };
    CHECK(receive(start));
    CHECK(!alerts.Apply(m,layout,start,true).moving);
    CHECK(!Find(layout,Action::Switch,0).alert && Find(layout,Action::Switch,1).alert);
    write("UPDATE Notification SET Payload='<badge value=\"none\"/>',ArrivalTime=13 WHERE HandlerId=2;");
    CHECK(receive(start+1s));
    alerts.Apply(m,layout,start+1s,true);
    CHECK(!Find(layout,Action::Switch,1).alert);
    write("UPDATE Notification SET Payload='<badge value=\"3\"/>',ArrivalTime=14 WHERE HandlerId=2;");
    CHECK(receive(start+2s));
    CHECK(alerts.Apply(m,layout,start+2170ms,true).moving && Find(layout,Action::Switch,1).alert);
    write("INSERT INTO Notification VALUES(2,'badge',15,'<badge value=\"0\"/>',NULL);");
    CHECK(receive(start+2500ms));
    CHECK(!alerts.Apply(m,layout,start+2500ms,true).moving && !Find(layout,Action::Switch,1).alert);
    write("INSERT INTO Notification VALUES(2,'badge',16,'<badge value=\"4\"/>',NULL);");
    CHECK(receive(start+3s));
    write("INSERT INTO Notification VALUES(1,'toast',13,NULL,NULL);");
    CHECK(receive(start+4s));
    alerts.Apply(m,layout,start+4s,true);
    CHECK(Find(layout,Action::Switch,0).alert);
    write("DROP TABLE Notification;");
    CHECK(!receive(start+8s));
    alerts.Apply(m,layout,start+8s,true);
    CHECK(Find(layout,Action::Switch,0).alert && Find(layout,Action::Switch,1).alert);
    alerts.Stop();
    MSG stale{};
    while (PeekMessageW(&stale,fixture.board,dockAlertChanged,dockAlertChanged,PM_REMOVE)) {}
    // 缺表使首读失败。忽略目录事件，只有服务自身的单次定时器才能触发后续扫描。
    CHECK(SetEnvironmentVariableW(L"LOCALAPPDATA",fixture.root.c_str()));
    alerts.Start(fixture.board);
    CHECK(SetEnvironmentVariableW(L"LOCALAPPDATA",n?prior:nullptr));
    CHECK(!receive(start,false));
    auto timestamp=[] {
        FILETIME t{};
        GetSystemTimeAsFileTime(&t);
        return std::bit_cast<long long>(t);
    };
    Sleep(25);
    const auto arrival=timestamp();
    write(("CREATE TABLE Notification(HandlerId INTEGER,Type TEXT,ArrivalTime INTEGER,Payload BLOB,ExpiryTime INTEGER);"
           "INSERT INTO Notification VALUES(1,'toast',"+std::to_string(arrival)+",NULL,NULL),"
           "(2,'badge',12,'<badge value=\"2\"/>',"+std::to_string(arrival+10000000)+"),"
           "(3,'badge',"+std::to_string(arrival)+",'<badge value=\"1\"/>',NULL);").c_str());
    CHECK(receive(start+500ms,false));
    CHECK(alerts.Apply(m,layout,start+670ms,true).moving);
    CHECK(Find(layout,Action::Switch,0).bouncing);
    const auto& history=Find(layout,Action::Switch,1);
    const auto& fresh=Find(layout,Action::Switch,2);
    CHECK(history.alert && !history.bouncing && !history.bounce64);
    CHECK(fresh.alert && fresh.bouncing && fresh.bounce64==960);
    CHECK(receive(start+1s,false));
    alerts.Apply(m,layout,start+1s,true);
    CHECK(Find(layout,Action::Switch,0).alert && !Find(layout,Action::Switch,1).alert);
    alerts.Refresh();
    alerts.Stop();
    for (int i=0;i<3;++i) {
        CHECK(SetEnvironmentVariableW(L"LOCALAPPDATA",fixture.root.c_str()));
        alerts.Start(fixture.board);
        CHECK(SetEnvironmentVariableW(L"LOCALAPPDATA",n?prior:nullptr));
        alerts.Refresh();
        alerts.Stop();
    }
}
} // namespace

int main() {
    try {
        Pulses();
        ShellEvents();
        KnownFolders();
        BadgeChanges();
        LateBadges();
        Notifications();
        DatabaseEvents();
        return 0;
    } catch (const std::exception& ex) {
        std::fprintf(stderr,"%s\n",ex.what());
        return 1;
    }
}
