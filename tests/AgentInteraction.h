#pragma once
// 由 PanelInteractions.cpp 引入，在屏幕之外的真实设置窗口上核对命令结果。
namespace lume {
void PanelTest::agentInteraction() {
    using namespace agent;
    namespace fs=std::filesystem;
    test::Profile profile;
    profile.open();
    test::AgentClient client;
    auto& model=app.model_;
    app.palette_.transparent=false;
    model.hideTaskbar=model.showDock=model.showMenuBar=model.stageMode=model.showZones=false;
    model.autoZones=false;
    const auto help=client.call(L"--agent-help");
    expect(help.GetNamedObject(L"settings").HasKey(L"autoStart"));
    auto before=client.call(L"--agent-list settings");
    expect(before.GetNamedBoolean(L"running") && !before.HasKey(L"desktop") && !before.HasKey(L"runtime"));
    const auto first=before.GetNamedString(L"revision");
    expect(!fs::exists(app.settings_) && !app.worker_.joinable());
    client.call(L"--agent-action",R"({"version":1,"action":"settings.open","page":"agent"})");
    expect(app.preferences_ && app.preferences_->page==SettingsView::Page::Agent);
    const auto view=client.call(L"--agent-list runtime").GetNamedObject(L"runtime");
    expect(view.GetNamedString(L"settingsPage")==L"agent" && view.HasKey(L"windows"));
    expect(view.HasKey(L"desktopAction") && !view.GetNamedBoolean(L"stageEnabled") && !view.GetNamedBoolean(L"trayCanExpand"));
    client.call(L"--agent-action",R"({"version":1,"action":"tray.native"})",4);
    client.call(L"--agent-action",R"({"version":1,"action":"tray.expand"})",4);
    client.call(L"--agent-action",R"({"version":1,"action":"tray.page","offset":0})",3);
    client.call(L"--agent-action",R"({"version":1,"action":"desktop.reveal","expected":"restoreAll"})",6);
    client.call(L"--agent-action",R"({"version":1,"action":"settings.open","page":"dock"})");
    const auto patch=JsonObject::Parse(LR"({"version":1,"settings":{"dockZoom":150,"zoneCounts":false,"autoStart":true}})");
    patch.SetNamedValue(L"ifRevision",Text(first));
    const auto body=winrt::to_string(patch.Stringify());
    const auto preview=client.call(L"--agent-preview -",body);
    expect(preview.GetNamedBoolean(L"changed") && !fs::exists(app.settings_) && AutoStart::Enabled()==false);
    expect(model.dockZoom==defaultDockZoom && app.preferences_->page==SettingsView::Page::Dock);
    const auto applied=client.call(L"--agent-apply",body);
    expect(applied.GetNamedString(L"revision")==preview.GetNamedString(L"revision"));
    expect(model.dockZoom==150 && !model.zoneCounts && AutoStart::Enabled()==true && !app.dirty_);
    expect(std::ranges::any_of(app.preferences_->rows,[](const auto& r) {
        return r.option==SettingsView::Option::DockZoom && r.index==150 && r.checked;
    }));
    client.call(L"--agent-apply",body,6);
    expect(!app.worker_.joinable());
    client.call(L"--agent-apply",R"({"version":1,"settings":{"autoStart":false}})");
    expect(AutoStart::Enabled()==false && app.preferences_->autoStart==false);
    client.call(L"--agent-action",R"({"version":1,"action":"settings.close"})");
    expect(!app.preferences_ && !app.settingsWindow_);
    client.call(L"--agent-action",R"({"version":1,"action":"calendar.select","date":20280229})");
    expect(IsWindowVisible(app.calendar_.hwnd) && model.calendarDate.wYear==2028 && model.calendarDate.wDay==29);
    client.call(L"--agent-action",R"({"version":1,"action":"calendar.select","date":20270229})",3);
    client.call(L"--agent-action",R"({"version":1,"action":"panels.close"})");
    expect(!IsWindowVisible(app.calendar_.hwnd));
    client.call(L"--agent-action",R"({"version":1,"action":"settings.open","page":"unknown"})",3);
    client.call(L"--agent-action",R"({"version":1,"action":"app.quit","unexpected":1})",3);
    client.call(L"--agent-action",R"({"version":1,"action":"system.open","target":"C:\\unlisted.exe"})",3);
    client.call(L"--agent-action",R"({"version":1,"action":"window.close","window":"unknown"})",3);
    client.call(L"--agent-action",R"({"version":1,"action":"tray.click","tray":"unknown"})",3);
    client.call(L"--agent-action",R"({"version":1,"action":"stage.page","index":0,"offset":0})",3);

    // 整理和原件改名使用空白测试文件夹，命令进程的计划及结果另存于父目录。
    const auto root=client.dir/L"桌面";
    expect(fs::create_directory(root));
    const auto old=root/L"甲.txt",other=root/L"乙.txt",target=root/L"新名字.txt";
    expect((std::ofstream(old)<<"original").good() && (std::ofstream(other)<<"keep").good());
    auto read=[&] {
        model.files=DesktopService({root.wstring()}).Snapshot(false);
        model.desktopReady=true;
        model.Classify();
        expect(model.files.size()==2 && !app.watchingFiles_ && !app.worker_.joinable());
    };
    read();
    // 手动放到离屏管理画布上，不接管系统桌面或启用真实目录监视。
    app.active_=true;
    auto& stack=model.zones.at(otherZone);
    stack.folded=true;
    app.RenderZones();
    auto visibleZone=[&] {
        auto list=client.call(L"--agent-list runtime").GetNamedObject(L"runtime").GetNamedArray(L"visibleZones");
        for (unsigned i=0;i<list.Size();++i)
            if (list.GetObjectAt(i).GetNamedNumber(L"zone")==otherZone) return list.GetObjectAt(i);
        throw std::runtime_error("missing folded zone");
    };
    const auto folded=visibleZone();
    expect(folded.GetNamedBoolean(L"folded") && folded.GetNamedNumber(L"count")==2 && folded.GetNamedNumber(L"maxOffset")==1);
    expect(folded.GetNamedValue(L"offset").ValueType()==JsonValueType::Null && folded.GetNamedArray(L"bounds").Size()==4);
    auto page=JsonObject::Parse(LR"({"version":1,"action":"zones.page","offset":1})");
    page.SetNamedValue(L"zone",Number(otherZone));
    client.call(L"--agent-action",winrt::to_string(page.Stringify()));
    expect(stack.browse==1 && visibleZone().GetNamedNumber(L"offset")==1);
    page.SetNamedValue(L"offset",Number(2));
    client.call(L"--agent-action",winrt::to_string(page.Stringify()),3);
    stack.folded=false;
    app.active_=false;
    app.RenderZones();
    const auto desktop=client.call(L"--agent-list desktop");
    expect(desktop.GetNamedObject(L"desktop").GetNamedArray(L"files").Size()==2);
    auto assign=JsonObject::Parse(LR"({"version":1,"desktop":{"zones":[{"name":"已分类","items":[]}]}})");
    assign.SetNamedValue(L"ifRevision",desktop.GetNamedValue(L"revision"));
    assign.GetNamedObject(L"desktop").GetNamedArray(L"zones").GetObjectAt(0).GetNamedArray(L"items").Append(Text(old.wstring()));
    read();
    client.call(L"--agent-apply -",winrt::to_string(assign.Stringify()));
    expect(model.assigned.at(old.wstring())==firstCustom);
    auto rename=JsonObject::Parse(LR"({"version":1,"action":"file.rename"})");
    rename.SetNamedValue(L"path",Text(old.wstring()));
    for (const auto name:{L"乙.txt",L"..\\外部.txt",L"坏\"名称.txt",L"CON",L"目标. "}) {
        rename.SetNamedValue(L"name",Text(name));
        read();
        client.call(L"--agent-action",winrt::to_string(rename.Stringify()),3);
        expect(fs::exists(old) && fs::exists(other) && !fs::exists(target));
    }
    rename.SetNamedValue(L"name",Text(target.filename().wstring()));
    read();
    const auto renamed=client.call(L"--agent-action",winrt::to_string(rename.Stringify()));
    expect(renamed.GetNamedBoolean(L"layoutSaved") && !fs::exists(old) && fs::exists(target));
    expect(model.assigned.at(target.wstring())==firstCustom && !model.assigned.contains(old.wstring()));
    read();
    client.call(L"--agent-action",winrt::to_string(rename.Stringify()),3);
    Model saved;
    expect(saved.Load(app.settings_) && saved.assigned.at(target.wstring())==firstCustom && saved.dockZoom==150);
    std::string bytes;
    expect(bool(std::ifstream(target)>>bytes) && bytes=="original");
    expect(bool(std::ifstream(other)>>bytes) && bytes=="keep");
    expect(fs::remove(target) && fs::remove(other) && fs::remove(root));
    expect(fs::remove(client.dir));
    std::puts("已核对跨进程读写、管道输入、版本保护、设置界面刷新、临时登录启动项、面板和隔离文件改名。");
}
} // namespace lume
