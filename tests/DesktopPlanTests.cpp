#include "src/Model.h"
#include "Services/DesktopPlan.h"
#include <roapi.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <source_location>
#include <stdexcept>

namespace {
using namespace lume;
namespace fs=std::filesystem;

void check(bool condition,std::source_location loc=std::source_location::current()) {
    if (!condition) throw std::runtime_error("桌面整理测试失败，第 "+std::to_string(loc.line())+" 行");
}

Model sample() {
    Model m;
    m.showZones=m.autoZones=false;
    m.files={{L"C:\\A\\周报.txt",L"周报.txt",L"文档"},
             {L"C:\\B\\周报.txt",L"周报.txt",L"文档"},
             {L"C:\\A\\资料",L"资料",L"文件夹"}};
    m.Classify();
    return m;
}

void manual(const std::wstring& settings) {
    Model empty;
    check(empty.showZones && empty.autoZones && empty.stageMode && empty.showDock && empty.showMenuBar);
    check(empty.HideNativeTaskbar() && empty.dockMagnify && empty.dockScreens && empty.dockDesktops &&
          empty.parkOnDesktop && empty.stageAnimations && empty.zoneCounts && empty.genieEffect &&
          empty.missionMotion && empty.autoUpdate && empty.missionKeys[0].key && empty.missionKeys[1].key);
    empty.showZones=empty.autoZones=false;
    check(empty.Zones().empty());
    auto m=sample();
    check(m.Zones().size()==1 && m.Zones().front().zone==otherZone);
    check(m.ZoneTitle(otherZone)==L"未分区" && m.zones.at(otherZone).files.size()==3);
    check(!m.Assign(m.files[0].path,1) && !m.MergeCategory(1,true));
    const int id=m.AddZone(L"资料箱");
    check(m.Assign(m.files[0].path,id) && m.zones.at(id).files==std::vector<int>{0});
    check(m.Assign(m.files[0].path,otherZone) && m.assigned.empty());
    check(m.Assign(m.files[1].path,id));
    m.showZones=true;
    m.zones.at(otherZone).title=L"其余";
    m.showDock=m.showMenuBar=false;
    check(m.ClampZone({0,0,m.width,m.height}).bottom()==m.height-12);
    check(m.Save(settings));
    auto copy=sample();
    check(copy.Load(settings) && !copy.autoZones && copy.showZones);
    check(!copy.showDock && !copy.showMenuBar && !copy.HideNativeTaskbar());
    check(copy.zones.at(id).files==std::vector<int>{1} && copy.ZoneTitle(otherZone)==L"未分区");
    copy.autoZones=true;
    copy.Classify();
    check(copy.ZoneTitle(otherZone)==L"其余" && copy.zones.at(1).files==std::vector<int>{2});
    check(copy.Assign(copy.files[0].path,1));
    copy.autoZones=false;
    copy.Classify();
    check(copy.zones.at(1).files.empty() && copy.zones.at(otherZone).files==std::vector<int>{0,2});
    check(copy.RemoveZone(id) && copy.zones.at(otherZone).files.size()==3);
    copy.autoZones=true;
    copy.Classify();
    check(copy.zones.at(1).files==std::vector<int>{0,2});
}

void migrate(const std::wstring& settings) {
    auto m=sample();
    // 旧版保存过其他设置，不等同于主动分区。
    check((std::ofstream(settings)<<"Lume-2 1 1 0\nOff\tdockMagnify\n").good());
    check(m.Load(settings) && !m.autoZones && !m.showZones && !m.dockMagnify);
    check(m.showDock && m.showMenuBar && m.zones.at(otherZone).files.size()==3);
    check((std::ofstream(settings)<<"Lume-2 1 1 0\nZ 6 0 0 0 0 0\tProject\n").good());
    check(m.Load(settings) && m.autoZones && m.showZones && m.zones.at(6).title==L"Project");
    check((std::ofstream(settings)<<"Lume-2 1 0 0\nMerged\t1\n").good());
    check(m.Load(settings) && m.autoZones && !m.showZones && m.zones.at(1).merged);
    check(m.Save(settings) && m.Load(settings) && m.autoZones && !m.showZones);
}

using namespace desktop;
using winrt::Windows::Data::Json::JsonObject;

constexpr std::string_view plan=R"json({
    "version":1,"showZones":true,"autoZones":false,
    "zones":[{"name":"本周","items":["C:\\B\\周报.txt"],"bounds":[80,90,244,200],
              "sort":"modified","folded":true},
             {"name":"常用","items":["C:\\A\\资料"],"sort":"name","descending":true}]
})json";

JsonObject parsed(const Result& result) {
    auto status=JsonObject::Parse(winrt::to_hstring(result.json));
    check(status.GetNamedBoolean(L"ok")==!result.code);
    if (result.code) check(status.GetNamedNumber(L"code")==result.code);
    return status;
}

void transactions(const std::wstring& settings) {
    auto m=sample();
    m.showMenuBar=m.dockScreens=m.autoUpdate=false;
    m.stageMode=true;
    check(!fs::exists(settings));
    auto list=parsed(Evaluate(m,settings,Operation::List,{}));
    check(list.GetNamedString(L"operation")==L"list" && !list.GetNamedBoolean(L"showZones"));
    check(list.GetNamedArray(L"files").Size()==3 && list.GetNamedArray(L"zones").Size()==1);
    check(list.GetNamedArray(L"zones").GetObjectAt(0).GetNamedString(L"name")==L"未分区");
    const auto before=winrt::to_string(list.GetNamedString(L"revision"));
    const auto guarded="{\"ifRevision\":\""+before+"\","+std::string(plan.substr(1));
    auto preview=parsed(Evaluate(m,settings,Operation::Preview,guarded));
    check(preview.GetNamedString(L"operation")==L"preview" && preview.GetNamedBoolean(L"showZones"));
    check(preview.GetNamedArray(L"zones").Size()==3);
    const auto files=preview.GetNamedArray(L"files");
    check(files.GetObjectAt(0).GetNamedNumber(L"zone")==otherZone);
    check(files.GetObjectAt(1).GetNamedNumber(L"zone")==firstCustom);
    check(files.GetObjectAt(2).GetNamedNumber(L"zone")==firstCustom+1);
    check(!fs::exists(settings) && !m.showZones && !m.autoZones && m.assigned.empty());
    check(Evaluate(m,L"",Operation::Apply,guarded).code==4 && m.assigned.empty() && !m.showZones);
    auto applied=parsed(Evaluate(m,settings,Operation::Apply,guarded));
    check(applied.GetNamedString(L"operation")==L"apply" && m.showZones && !m.autoZones);
    check(applied.GetNamedString(L"revision")==preview.GetNamedString(L"revision"));
    check(m.zones.at(firstCustom).order==ZoneOrder{ZoneSort::Modified,true});
    check(m.zones.at(firstCustom).placement==Box{80,90,244,200} && m.zones.at(firstCustom).folded);
    check(m.zones.at(firstCustom+1).order==ZoneOrder{ZoneSort::Name,true});
    check(Evaluate(m,settings,Operation::Apply,guarded).code==6);
    check(!Evaluate(m,settings,Operation::Apply,plan).code && m.zones.size()==7);
    auto saved=sample();
    check(saved.Load(settings) && saved.assigned==m.assigned && saved.showZones);
    check(!saved.showMenuBar && !saved.dockScreens && !saved.autoUpdate && saved.stageMode);
    const auto updated=Evaluate(saved,settings,Operation::Apply,
        "\xef\xbb\xbf" R"({"version":1,"showZones":false,"autoZones":true,"unassign":["C:\\A\\资料"],
                           "zones":[{"id":6,"bounds":[],"folded":false}]})");
    check(!updated.code && !saved.showZones && saved.autoZones && saved.assigned.size()==1);
    check(saved.zones.at(1).files==std::vector<int>{2} && saved.zones.at(3).files==std::vector<int>{0});
    check(!saved.zones.at(6).folded && saved.zones.at(6).placement==Box{});
    check(fs::remove(settings));
}

void invalidPlans(const std::wstring& settings) {
    auto m=sample();
    for (const auto* input:{
        "", "{}", "{\"version\":", "\xff\xfe", R"({"version":2})",
        R"({"version":1,"hideTaskbar":false})",
        R"({"version":1,"showZones":"true"})",
        R"({"version":1,"showZones":true,"zones":[{"name":"第一组"},{"name":"第二组","items":["missing"]}]})",
        R"({"version":1,"zones":[{"name":"   "}]})",
        R"({"version":1,"zones":[{"name":"x\u0000y"}]})",
        R"({"version":1,"zones":[{"name":"x","items":["C:\\A\\资料","C:\\A\\资料"]}]})",
        R"({"version":1,"zones":[{"name":"x","items":["C:\\B\\周报.txt"]}],"unassign":["C:\\B\\周报.txt"]})",
        R"({"version":1,"zones":[{"name":"x","items":["C:\\B\\..\\A\\资料"]}]})",
        R"({"version":1,"zones":[{"name":"x","items":["周报.txt"]}]})",
        R"({"version":1,"zones":[{"name":"x","unknown":2}]})",
        R"({"version":1,"zones":[{"name":"x","sort":"abc"}]})",
        R"({"version":1,"zones":[{"name":"x","bounds":[10,10,20]}]})",
        R"({"version":1,"zones":[{"name":"x","bounds":[10,0.5,20,20]}]})",
        R"({"version":1,"zones":[{"name":"x","bounds":[10,10,0,20]}]})",
        R"({"version":1,"zones":[{"id":66}]})",
        R"({"version":1,"zones":[{"id":1}]})",
        R"({"version":1,"zones":[{"id":5,"items":["C:\\B\\周报.txt"]}]})",
        R"({"version":1,"zones":[{"name":"x"},{"name":"x"}]})"}) {
        const auto bad=Evaluate(m,settings,Operation::Apply,input);
        if (bad.code!=3) std::cerr<<input<<'\n';
        check(bad.code==3 && parsed(bad).GetNamedNumber(L"code")==3);
        check(!m.showZones && !m.autoZones && m.zones.size()==5 && m.assigned.empty());
    }
    check(Evaluate(m,settings,Operation::Apply,std::string(maxPlanBytes+1,' ')).code==3);
    check(m.AddZone(L"重复") && m.AddZone(L"重复"));
    check(Evaluate(m,settings,Operation::Apply,R"({"version":1,"zones":[{"name":"重复"}]})").code==3);
    check(!fs::exists(settings));
}

struct TestWindow {
    Model model=sample();
    std::wstring settings;
    bool busy=true;
    int writes{},requests{};
    static LRESULT CALLBACK procedure(HWND h,UINT msg,WPARAM w,LPARAM l) {
        if (msg==WM_NCCREATE)
            SetWindowLongPtrW(h,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(
                reinterpret_cast<const CREATESTRUCTW*>(l)->lpCreateParams));
        if (msg!=WM_COPYDATA || !IsDesktopPlan(l)) return DefWindowProcW(h,msg,w,l);
        auto& self=*reinterpret_cast<TestWindow*>(GetWindowLongPtrW(h,GWLP_USERDATA));
        ++self.requests;
        bool changed{};
        auto result=HandleDesktopPlan(self.model,self.settings,l,self.busy,changed);
        self.busy=false;
        if (changed) ++self.writes;
        return result;
    }
};

// 使用私有的消息窗口验证跨进程传输，不访问常驻实例或用户配置。
int client(HWND h) {
    wchar_t name[64]{};
    if (!GetClassNameW(h,name,64) || wcscmp(name,L"Lume.Test.DesktopPlan")) return 2;
    const auto preview=parsed(Forward(h,Operation::Preview,plan));
    const auto commit=parsed(Forward(h,Operation::Apply,plan));
    const auto after=parsed(Forward(h,Operation::List,{}));
    check(preview.GetNamedString(L"revision")==commit.GetNamedString(L"revision"));
    check(commit.GetNamedString(L"revision")==after.GetNamedString(L"revision"));
    return 0;
}

void crossProcess(HWND h) {
    wchar_t path[MAX_PATH]{};
    const auto length=GetModuleFileNameW(nullptr,path,MAX_PATH);
    check(length && length<MAX_PATH);
    auto command=L"\""+std::wstring(path)+L"\" "+std::to_wstring(reinterpret_cast<UINT_PTR>(h));
    STARTUPINFOW start{sizeof(start)};
    PROCESS_INFORMATION child{};
    check(CreateProcessW(path,command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,
                         nullptr,nullptr,&start,&child));
    winrt::handle process(child.hProcess),thread(child.hThread);
    const auto until=GetTickCount64()+20000;
    while (GetTickCount64()<until) {
        const auto status=MsgWaitForMultipleObjects(1,&child.hProcess,FALSE,200,QS_ALLINPUT);
        if (status==WAIT_OBJECT_0) break;
        check(status!=WAIT_FAILED);
        MSG msg{};
        while (PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) DispatchMessageW(&msg);
    }
    DWORD code{};
    check(GetExitCodeProcess(child.hProcess,&code) && !code);
}

void live(const std::wstring& settings) {
    TestWindow app;
    app.settings=settings;
    WNDCLASSW wc{};
    wc.hInstance=GetModuleHandleW(nullptr);
    wc.lpszClassName=L"Lume.Test.DesktopPlan";
    wc.lpfnWndProc=TestWindow::procedure;
    check(RegisterClassW(&wc)!=0);
    HWND h=CreateWindowW(wc.lpszClassName,L"",0,0,0,0,0,HWND_MESSAGE,nullptr,wc.hInstance,&app);
    check(h && !IsDesktopPlan(0));
    COPYDATASTRUCT wrong{};
    check(!IsDesktopPlan(reinterpret_cast<LPARAM>(&wrong)));
    check(!Forward(h,Operation::List,{}).code && app.requests==2);
    check(!Forward(h,Operation::Preview,plan).code && !app.writes && !fs::exists(settings));
    check(Forward(h,Operation::Apply,"{}").code==3 && !app.writes && !fs::exists(settings));
    app.busy=true;
    crossProcess(h);
    check(app.writes==1 && app.model.showZones);
    check(fs::remove(settings));
    check(DestroyWindow(h) && UnregisterClassW(wc.lpszClassName,wc.hInstance));
}

void realFiles(const fs::path& root) {
    const auto file=root/L"周报.txt";
    check((std::ofstream(file)<<"original").good());
    auto m=Model{};
    m.files=DesktopService({root.wstring()}).Snapshot(false);
    check(m.files.size()==1 && !m.files[0].icon && m.files[0].path==file.wstring());
    m.Classify();
    const auto settings=root/L"desktop.layout";
    auto path=winrt::to_string(winrt::Windows::Data::Json::JsonValue::CreateStringValue(file.wstring()).Stringify());
    auto json="{\"version\":1,\"zones\":[{\"name\":\"项目\",\"items\":["+path+"]}]}";
    check(!Evaluate(m,settings.wstring(),Operation::Apply,json).code);
    std::string original;
    check(bool(std::ifstream(file)>>original) && original=="original" && m.assigned.at(file.wstring())==firstCustom);
    check(fs::remove(settings) && fs::remove(file));
}
}

int wmain(int argc,wchar_t** args) {
    if (FAILED(RoInitialize(RO_INIT_SINGLETHREADED))) return 2;
    struct Cleanup {~Cleanup() {RoUninitialize();}} cleanup;
    const auto root=fs::current_path()/("desktop-plan-"+std::to_string(GetCurrentProcessId()));
    try {
        if (argc==2) return client(reinterpret_cast<HWND>(std::wcstoull(args[1],nullptr,10)));
        check(fs::create_directory(root));
        const auto settings=(root/L"desktop.layout").wstring();
        manual(settings);
        migrate(settings);
        check(fs::remove(settings));
        transactions(settings);
        invalidPlans(settings);
        live(settings);
        realFiles(root);
        check(fs::remove(root));
    } catch (const std::exception& error) {
        std::cerr<<error.what()<<'\n';
        return 1;
    }
    return 0;
}
