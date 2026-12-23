#include "Services/Agent.h"
#include "Services/AgentActions.h"
#include "src/Preferences.h"
#include "Services/StartupSettings.h"
#include "IsolatedProfile.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <roapi.h>
#include <stdexcept>

namespace {
using namespace lume;
using namespace lume::agent;
namespace fs=std::filesystem;
#define check(condition) do { if (!(condition)) throw std::runtime_error("agent test failed at " + std::to_string(__LINE__)); } while (false)
using Op=desktop::Operation;

JsonObject parsed(const Result& result,int code=0) {
    if (result.code!=code) {
        std::cerr<<result.code<<" expected "<<code<<" "<<result.json.substr(0,220)<<'\n';
        throw std::runtime_error("unexpected result");
    }
    auto response=JsonObject::Parse(winrt::to_hstring(result.json));
    check(response.GetNamedBoolean(L"ok")==!code);
    if (code) check(response.GetNamedNumber(L"code")==code);
    return response;
}

struct Live:Runtime {
    bool accept{true};
    int commits{},keys{},actionsSeen{};
    JsonObject Inspect() const override {
        JsonObject info;
        info.SetNamedValue(L"title",Text(L"仅实时清单可见"));
        return info;
    }
    Result Execute(const JsonObject&) override {
        ++actionsSeen;
        return {0,R"({"ok":true})"};
    }
    bool PrepareKeys(const std::array<MissionKey,2>&,const std::array<bool,2>&) override {++keys;return accept;}
    void CommitKeys() override {check(accept);}
    std::function<bool()> after;
    bool Committed(const Model&) override {++commits;return !after || after();}
};

struct Profile {
    std::wstring path;
    Model model;
    bool login{};
    int switches{};
    Environment env{nullptr,false,[this](bool enabled) {++switches;login=enabled;return true;}};
    explicit Profile(std::wstring file):path(std::move(file)) {
        model.stageDisplays={{nullptr,123,L"主屏",{0,0,1920,1080}},{nullptr,321,L"副屏",{1920,0,3600,1080}}};
        auto& item=model.files.emplace_back();
        item.path=L"C:\\示例\\周报.txt";
        item.name=L"周报.txt";
        item.category=L"文档";
        model.Classify();
        check(model.AddPin({L"C:\\Demo\\A.exe",{},L"初始"}));
    }
    JsonObject run(Op op,std::string_view plan={},int code=0) {
        return parsed(agent::Evaluate(model,path,op,plan,env),code);
    }
};

void discovery() {
    const auto help=parsed(Help());
    auto fields=help.GetNamedObject(L"settings");
    const auto state=Settings(Model{},false);
    check(state.Size()==fields.Size() && fields.Size()==25);
    for (const auto& entry:state) check(fields.HasKey(entry.Key()));
    check(help.GetNamedObject(L"actions").Size()==std::size(actions));
    for (const auto& entry:actions) check(help.GetNamedObject(L"actions").HasKey(entry.action));
    check(!NeedsDesktop(Op::AgentSettings,{}) && !NeedsDesktop(Op::AgentRuntime,{}));
    check(NeedsDesktop(Op::AgentList,{}) && NeedsDesktop(Op::AgentDesktop,{}));
    check(NeedsDesktop(Op::AgentAction,R"({"action":"file.open"})"));
    check(!NeedsDesktop(Op::AgentAction,R"({"action":"settings.open"})"));
    check(!NeedsDesktop(Op::AgentApply,R"({"settings":{"showDock":false}})"));
}

void transactions(const fs::path& root) {
    Profile p((root/L"app.layout").wstring());
    Live live;
    p.env.live=&live;
    auto list=p.run(Op::AgentList);
    check(list.GetNamedBoolean(L"running") && list.GetNamedObject(L"runtime").HasKey(L"title"));
    const auto revision=list.GetNamedString(L"revision");
    auto settings=p.run(Op::AgentSettings);
    check(!settings.HasKey(L"desktop") && !settings.HasKey(L"runtime") && settings.HasKey(L"pins"));
    auto desk=p.run(Op::AgentDesktop);
    check(!desk.HasKey(L"settings") && !desk.HasKey(L"runtime") && desk.HasKey(L"desktop"));
    auto runtime=p.run(Op::AgentRuntime);
    check(!runtime.HasKey(L"desktop") && !runtime.HasKey(L"settings") && runtime.HasKey(L"runtime"));
    auto patch=JsonObject::Parse(LR"json({
        "version":1,
        "settings":{"showDock":false,"showMenuBar":false,"hideTaskbar":false,
            "dockScreens":false,"dockDesktops":false,"dockMagnify":false,"dockStyle":"opaque","dockZoom":200,
            "stageMode":false,"stageAnimations":false,"parkOnDesktop":false,"zoneCounts":false,
            "autoUpdate":false,"autoStart":true,"missionMotion":false,"missionPinned":false,
            "missionGestures":false,"genieEffect":false,"tabPreviews":false,
            "missionKeyAll":"Ctrl+Shift+F8","missionKeyCurrent":"","zoneStyle":"dark"},
        "displays":[{"index":1,"reserve":false,"side":"right"},{"id":"0000000000000141","side":"left"}],
        "pins":[{"name":"第二项","path":"C:\\Demo\\B.exe"},{"name":"第一项","path":"C:\\Demo\\A.exe"}],
        "desktop":{"showZones":false,"autoZones":false,"zones":[{"name":"工作","items":["C:\\示例\\周报.txt"]}]}
    })json");
    patch.SetNamedValue(L"ifRevision",Text(revision));
    const auto bytes=winrt::to_string(patch.Stringify());
    const auto preview=p.run(Op::AgentPreview,bytes);
    check(preview.GetNamedBoolean(L"changed") && preview.GetNamedString(L"previousRevision")==revision);
    check(!live.keys && !live.commits && !p.switches && !fs::exists(p.path));
    check(p.run(Op::AgentList).GetNamedString(L"revision")==revision);
    live.accept=false;
    p.run(Op::AgentApply,bytes,5);
    check(!live.commits && !p.login && !fs::exists(p.path));
    live.accept=true;
    const auto after=p.run(Op::AgentApply,bytes);
    check(live.commits==1 && live.keys==2 && p.login && p.switches==1);
    check(after.GetNamedString(L"revision")==preview.GetNamedString(L"revision"));
    check(p.run(Op::AgentList).GetNamedString(L"revision")==after.GetNamedString(L"revision"));
    p.run(Op::AgentApply,bytes,6);
    check(live.commits==1 && p.switches==1);
    Model copy;
    copy.files=p.model.files;
    copy.stageDisplays=p.model.stageDisplays;
    check(copy.Load(p.path));
    for (const auto& option:preferences) check(!(copy.*option.value));
    for (const auto& option:layoutFlags) check(!(copy.*option.value));
    check(copy.dockStyle==DockStyle::Opaque && copy.zoneStyle==ZoneStyle::Dark && copy.dockZoom==200);
    check(copy.missionKeys[0].key==VK_F8 && copy.missionKeys[0].modifiers==(MOD_CONTROL|MOD_SHIFT) && !copy.missionKeys[1].key);
    check(copy.PinnedCount()==2 && copy.pins[0].target.name==L"第二项");
    check(copy.StagePosition(0)==StageSide::Right && !copy.ReserveStage(0) && copy.StagePosition(1)==StageSide::Left);
    check(copy.zones.at(firstCustom).files.size()==1);
    p.env.live=nullptr;
    auto loaded=parsed(agent::Evaluate(copy,p.path,Op::AgentList,{},p.env));
    check(loaded.GetNamedString(L"revision")==after.GetNamedString(L"revision"));
    p.run(Op::AgentAction,R"({"version":1,"action":"settings.open","page":"agent"})",5);
    p.env.live=&live;
    p.run(Op::AgentAction,R"({"version":1,"action":"settings.open","page":"agent"})");
    check(live.actionsSeen==1);
    const auto stable=p.run(Op::AgentApply,R"({"version":1,"settings":{"dockZoom":200}})");
    check(!stable.GetNamedBoolean(L"changed") && live.commits==1);
    live.after=[&] {p.model.showZones=false;return p.model.Save(p.path);};
    const auto adjusted=p.run(Op::AgentApply,R"({"version":1,"desktop":{"showZones":true}})",4);
    check(adjusted.GetNamedBoolean(L"adjusted") && !adjusted.GetNamedBoolean(L"changed"));
    check(!adjusted.GetNamedObject(L"desktop").GetNamedBoolean(L"showZones"));
    check(adjusted.GetNamedString(L"revision")==p.run(Op::AgentDesktop).GetNamedString(L"revision"));
    check(fs::remove(p.path));
}

void invalid(const fs::path& root) {
    Profile p((root/L"rejected.layout").wstring());
    const auto revision=p.run(Op::AgentList).GetNamedString(L"revision");
    for (const auto bytes:{
        R"({})",R"({"version":2,"settings":{}})",R"({"version":1})",R"({"version":1,"oops":true})",
        R"({"version":1,"settings":{"unknown":true}})",R"({"version":1,"settings":{"autoStart":1}})",
        R"({"version":1,"settings":{"dockZoom":125,"dockZoom":150}})",
        R"({"version":1,"settings":{"dockZoom":125,"dock\u005aoom":150}})",
        R"({"version":1,"settings":{"showDock":false,"dockZoom":180}})",
        R"({"version":1,"settings":{"zoneStyle":"red"}})",R"({"version":1,"settings":{"dockStyle":null}})",
        R"({"version":1,"settings":{"missionKeyAll":"Ctrl+Alt+D"}})",
        R"({"version":1,"settings":{"missionKeyAll":"Ctrl+Alt+Down"}})",
        R"({"version":1,"settings":{"missionKeyCurrent":"Alt+F4"}})",R"({"version":1,"settings":{"missionKeyAll":"F12"}})",
        R"({"version":1,"settings":{"missionKeyAll":"Ctrl+X\u0000bad"}})",
        R"({"version":1,"settings":{"zoneCounts":false},"desktop":{"zoneCounts":true}})",
        R"({"version":1,"displays":[{"index":1,"side":"right"},{"index":1,"reserve":true}]})",
        R"({"version":1,"displays":[{"id":"unknown","side":"left"}]})",
        R"({"version":1,"displays":[{"index":1.5,"side":"left"}]})",
        R"({"version":1,"pins":[{"name":"test","path":"..\\bad.exe"}]})",
        R"({"version":1,"pins":[{"name":"exe","path":"C:\\Apps\\X.exe","args":"ignored"}]})",
        R"({"version":1,"pins":[{"name":"test","path":"C:\\A\\w.exe"},{"name":"other","path":"C:\\a\\W.exe"}]})",
        R"({"version":1,"pins":[{"window":"unknown"}]})",
        R"({"version":1,"settings":{"autoStart":true},"desktop":{"zones":[{"id":1,"remove":true}]}})"
    }) {
        p.run(Op::AgentApply,bytes,3);
        check(!p.login && !p.switches && !fs::exists(p.path));
        check(p.run(Op::AgentList).GetNamedString(L"revision")==revision);
    }
    p.run(Op::AgentApply,std::string(desktop::maxPlanBytes+1,'x'),3);
    p.run(Op::AgentApply,std::string("bad\xff"),3);
    p.run(Op::AgentApply,"\xef\xbb\xbf" R"({"version":1,"ifRevision":"stale","settings":{"showDock":false}})",6);
    p.env.autoStart.reset();
    p.run(Op::AgentApply,R"({"version":1,"settings":{"autoStart":true}})",3);
    p.env.autoStart=false;
    p.path=(root/L"missing"/L"save.layout").wstring();
    p.run(Op::AgentApply,R"({"version":1,"settings":{"autoStart":true,"showDock":false}})",4);
    check(!p.login && p.switches==2 && p.model.showDock);
}

void offline(const fs::path& root) {
    test::Profile isolated;
    isolated.open();
    const auto path=(root/L"离线设置.layout").wstring();
    const auto desktopDir=root/L"模拟桌面";
    const auto sample=desktopDir/L"周报 文档.txt";
    DesktopService files({desktopDir.wstring()});
    auto run=[&](Op op,std::string_view body={},int code=0) {
        return parsed(desktop::Offline(path,op,body,&files),code);
    };
    const auto initial=run(Op::AgentSettings);
    check(!initial.GetNamedBoolean(L"running") && !fs::exists(path));
    check(!run(Op::AgentRuntime).GetNamedObject(L"runtime").Size());
    run(Op::AgentAction,R"({"version":1,"action":"settings.open","page":"agent"})",5);
    constexpr auto disable=R"({"version":1,"settings":{"autoStart":false}})";
    run(Op::AgentPreview,disable);
    check(!fs::exists(path) && AutoStart::Enabled()==false);
    run(Op::AgentApply,disable);
    Model launched;
    check(LoadStartupSettings(launched,path)==StartupSettings::Loaded && AutoStart::Enabled()==false);
    check(fs::create_directory(desktopDir));
    check((std::ofstream(sample)<<"sample").good());
    const auto list=run(Op::AgentList);
    check(list.GetNamedObject(L"desktop").GetNamedArray(L"files").Size()==1);
    const auto file=list.GetNamedObject(L"desktop").GetNamedArray(L"files").GetObjectAt(0);
    check(file.GetNamedNumber(L"sizeBytes")==6 && file.GetNamedString(L"modifiedUtc").size()==24);
    check(std::wstring_view(file.GetNamedString(L"createdUtc")).ends_with(L"Z"));
    check(!run(Op::List).GetNamedArray(L"files").GetObjectAt(0).HasKey(L"sizeBytes"));
    auto plan=JsonObject::Parse(LR"({"version":1,"settings":{"dockZoom":150},"desktop":{"zones":[{"name":"交付","items":[]}]}})");
    plan.SetNamedValue(L"ifRevision",list.GetNamedValue(L"revision"));
    plan.GetNamedObject(L"desktop").GetNamedArray(L"zones").GetObjectAt(0).GetNamedArray(L"items").Append(Text(sample.wstring()));
    const auto request=winrt::to_string(plan.Stringify());
    const auto preview=run(Op::AgentPreview,request);
    check(run(Op::AgentList).GetNamedString(L"revision")==list.GetNamedString(L"revision"));
    const auto applied=run(Op::AgentApply,request);
    check(applied.GetNamedString(L"revision")==preview.GetNamedString(L"revision"));
    check(run(Op::AgentList).GetNamedString(L"revision")==applied.GetNamedString(L"revision"));
    run(Op::AgentApply,request,6);
    run(Op::AgentApply,R"({"version":1,"settings":{"zoneCounts":false}})");
    Model saved;
    check(saved.Load(path) && saved.assigned.at(sample.wstring())==firstCustom && saved.dockZoom==150 && !saved.zoneCounts);
    check(fs::remove(sample) && fs::remove(desktopDir));
    check((std::ofstream(path)<<"unrecognized").good());
    run(Op::AgentApply,disable,4);
    std::string unchanged;
    check(bool(std::ifstream(path)>>unchanged) && unchanged=="unrecognized");
    check(fs::remove(path) && !fs::exists(path+L".tmp"));
}

void suspended(const fs::path& root) {
    Profile p((root/L"suspended.layout").wstring());
    Live live;
    p.env.live=&live;
    p.model.stageMode=p.model.showZones=true;
    for (const auto key:{&Model::showDock,&Model::showMenuBar,&Model::hideTaskbar,&Model::stageMode,&Model::showZones})
        p.model.Suspend(key);
    p.run(Op::AgentPreview,R"({"version":1,"settings":{"showDock":false}})");
    p.run(Op::AgentApply,R"({"version":1,"settings":{"dockZoom":150}})");
    Model copy;
    check(copy.Load(p.path) && copy.showDock && copy.showMenuBar && copy.hideTaskbar && copy.stageMode && copy.showZones);
    check(!p.model.showDock && !p.model.stageMode && !p.model.showZones);
    p.run(Op::AgentApply,R"({"version":1,"desktop":{"showZones":true}})");
    check(p.model.showZones && !p.model.stageMode && live.commits==2);
    p.run(Op::AgentApply,R"({"version":1,"settings":{"stageMode":false,"showMenuBar":false}})");
    check(copy.Load(p.path) && !copy.stageMode && !copy.showMenuBar && copy.hideTaskbar && copy.showDock && copy.showZones);
    check((std::ofstream(p.path)<<"broken").good() && !p.model.Load(p.path));
    p.run(Op::AgentApply,R"({"version":1,"settings":{"dockZoom":125}})",4);
    check(fs::file_size(p.path)==6 && fs::remove(p.path));
}

void partial(const fs::path& root) {
    Profile p((root/L"scoped.layout").wstring());
    const auto previous=p.run(Op::AgentSettings).GetNamedString(L"revision");
    p.model.AddZone(L"其他改动");
    auto patch=JsonObject::Parse(LR"({"version":1,"settings":{"dockZoom":150}})");
    patch.SetNamedValue(L"ifRevision",Text(previous));
    auto after=p.run(Op::AgentApply,winrt::to_string(patch.Stringify()));
    check(!after.HasKey(L"desktop") && p.model.dockZoom==150 && p.model.zones.at(firstCustom).title==L"其他改动");
    p.run(Op::AgentApply,winrt::to_string(patch.Stringify()),6);
    patch.SetNamedValue(L"ifRevision",after.GetNamedValue(L"revision"));
    patch.SetNamedValue(L"desktop",JsonObject{});
    p.run(Op::AgentApply,winrt::to_string(patch.Stringify()),6);
    p.run(Op::AgentApply,R"({"version":1,"pins":[]})");
    check(!p.model.PinnedCount() && p.model.dockZoom==150);
    const auto demo=parsed(Help()).GetNamedObject(L"examples");
    for (const auto* name:{L"settings",L"desktop",L"display"})
        p.run(Op::AgentPreview,winrt::to_string(demo.GetNamedObject(name).Stringify()));
    check(fs::remove(p.path));
}
}

int main() {
    if (FAILED(RoInitialize(RO_INIT_SINGLETHREADED))) return 2;
    struct Cleanup {~Cleanup(){RoUninitialize();}} cleanup;
    const auto root=fs::current_path()/("agent-tests-"+std::to_string(GetCurrentProcessId()));
    try {
        check(fs::create_directory(root));
        discovery();
        transactions(root);
        invalid(root);
        offline(root);
        suspended(root);
        partial(root);
        check(fs::remove(root));
        std::cout<<"Verified discovery, scoped queries, previews, settings, shortcuts, pins, displays, zones, conflicts and rollback.\n";
    } catch (const winrt::hresult_error& e) {
        std::cerr<<winrt::to_string(e.message())<<'\n';return 1;
    } catch (const std::exception& e) {
        std::cerr<<e.what()<<'\n';return 1;
    }
    return 0;
}
