#include "src/Model.h"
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
    m.files={{L"C:\\A\\周报.txt",L"周报.txt",L"文档"},
             {L"C:\\B\\周报.txt",L"周报.txt",L"文档"},
             {L"C:\\A\\资料",L"资料",L"文件夹"}};
    m.Classify();
    return m;
}

void manual(const std::wstring& settings) {
    Model empty;
    check(!empty.showZones && !empty.autoZones && empty.Zones().empty());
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
}

int main() {
    const auto root=fs::current_path()/("desktop-plan-"+std::to_string(GetCurrentProcessId()));
    try {
        check(fs::create_directory(root));
        const auto settings=(root/L"desktop.layout").wstring();
        manual(settings);
        migrate(settings);
        check(fs::remove(settings));
        check(fs::remove(root));
    } catch (const std::exception& error) {
        std::cerr<<error.what()<<'\n';
        return 1;
    }
    return 0;
}
