#include "src/ZoneSnap.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <source_location>
#include <stdexcept>

namespace {
using namespace lume;
void check(bool ok,std::source_location loc=std::source_location::current()) {
    if (!ok) throw std::runtime_error("分区设置失败，第 "+std::to_string(loc.line())+" 行");
}
void oldTop(const std::filesystem::path& file) {
    // 旧版紧贴工具栏的分区跟随新顶边，手动摆在其他高度的分区保持不变。
    {
        std::ofstream legacy(file,std::ios::binary);
        legacy<<"\xEF\xBB\xBF" "Lume-2 1 1 0\nZoneMode\tManual\n"
                "Z 6 1 40 80 312 228\t顶部\nSort 6 1\tSize\n"
                "Z 7 0 410 81 256 190\t自定\n"
                "Z 8 0 0 0 0 0\t自动\n";
        check(bool(legacy));
    }
    Model m;
    check(m.Load(file.wstring()) && m.showZones && !m.autoZones);
    auto& pinned=m.zones.at(6);
    check(pinned.folded && pinned.placement==Box{40,0,312,228});
    check(pinned.order==ZoneOrder{ZoneSort::Size,true});
    check(m.zones.at(7).placement==Box{410,81,256,190} && !m.zones.at(8).placement.w);
    for (int width:{800,1600}) {
        m.width=width;
        const auto top=m.Zones(true).front().bounds;
        check(top==Box{40,width>840?zoneGap:12,312,m.ZoneMetrics().header});
        m.overlay=true;
        check(m.Zones(true).front().bounds.y==m.Board().bounds.bottom()+zoneGap);
        m.overlay=false;
        check(m.Zones(true).front().bounds==top);
    }
    // 新版主动指定的 80 必须能原样保存，管理工具栏打开时保存也不能把临时让位写回。
    m.zones.at(7).placement.y=80;
    m.overlay=true;
    check(m.Save(file.wstring()));
    Model next;
    check(next.Load(file.wstring()) && next.zones.at(6).placement==pinned.placement);
    check(next.Zones(true).front().bounds.y==zoneGap && next.zones.at(7).placement==Box{410,80,256,190});
}
void resizedLayout(const std::filesystem::path& file) {
    for (const bool overlay:{false,true}) {
        Model m;
        m.autoZones=false;
        m.overlay=overlay;
        const int id=m.AddZone(L"已缩放");
        m.zones.at(id).placement={260,240,310,192};
        ZoneSnap drag(m,m.Zones(true).front(),HTTOPLEFT);
        const auto preview=drag.Preview(-110,-60);
        check(preview==Box{150,180,420,252} && drag.Finish(m,false));
        check(m.Save(file.wstring()));
        Model restored;
        check(restored.Load(file.wstring()) && restored.zones.at(id).placement==preview);
        check(restored.Zones().front().bounds==preview);
    }
}
}

void TestZoneSort() {
    namespace fs=std::filesystem;
    using K=ZoneSort;
    Model m;
    m.autoZones=true;
    // 延续扫描结果的默认顺序。快捷方式的显示名没有扩展名，同名项来自不同桌面。
    m.files={
        {L"E:\\A.v1",L"A.v1",L"文件夹",{},5,3,0},
        {L"E:\\Link.lnk",L"Link",L"应用",{},3,5,22},
        {L"E:\\Doc2.txt",L"Doc2.txt",L"文档",{},4,1,0x100000002ULL},
        {L"C:\\Doc10.TXT",L"Doc10.TXT",L"文档",{},2,2,12},
        {L"E:\\Doc10.TXT",L"Doc10.TXT",L"文档",{},2,2,12},
        {L"E:\\Img.jpg",L"Img.jpg",L"图片",{},1,4,3},
        {L"E:\\other",L"other",L"其他",{},6,6,4}
    };
    auto id=m.AddZone(L"工作台");
    for (int i=0;i<6;++i) m.assigned[m.files[i].path]=id;
    m.Classify();
    auto& zone=m.zones.at(id);
    const auto original=zone.files;
    m.selectedFile=m.files[2].path;
    check(original==std::vector<int>{0,1,2,3,4,5});
    auto apply=[&](K key,bool desc,std::vector<int> want) {
        zone.offset=80;
        zone.browse=1;
        check(m.SetZoneOrder(id,{key,desc}));
        check(!m.SetZoneOrder(id,{key,desc}));
        check(zone.files==want && !zone.offset && zone.browse==-1);
        check(m.selectedFile==m.files[2].path && m.zones.at(5).files==std::vector<int>{6});
        m.Classify();
        check(zone.files==want);
        const auto view=m.ZoneView(zone,{50,100,472,228});
        std::vector<int> buttons;
        for (const auto& b:view.buttons) if (b.action==Action::File) buttons.push_back(b.index);
        check(buttons==want);
    };
    apply(K::Name,false,{0,2,3,4,5,1});
    apply(K::Name,true,{1,5,3,4,2,0});
    apply(K::Type,false,{0,5,1,2,3,4});
    apply(K::Type,true,{0,2,3,4,1,5});
    apply(K::Modified,false,{5,3,4,1,2,0});
    apply(K::Modified,true,{0,2,1,3,4,5});
    apply(K::Created,false,{2,3,4,0,5,1});
    apply(K::Created,true,{1,5,0,3,4,2});
    apply(K::Size,false,{5,3,4,1,2,0});
    apply(K::Size,true,{2,1,3,4,5,0});
    apply(K::Default,true,{5,4,3,2,1,0});
    apply(K::Default,false,original);
    check(!m.SetZoneOrder(id,{K(-1)}) && !m.SetZoneOrder(99,{K::Name}));
    check(!ZoneOrder::For(K::Name).descending && ZoneOrder::For(K::Created).descending);
    check(m.SetZoneOrder(id,ZoneOrder::For(K::Modified)));
    check(m.SetZoneOrder(5,ZoneOrder::For(K::Type)));
    check(m.Assign(m.files[6].path,id) && zone.files.front()==6);
    zone.folded=true;
    const auto file=fs::current_path()/(L"zone-sort-"+std::to_wstring(GetCurrentProcessId())+L".layout");
    check(!fs::exists(file) && m.Save(file.wstring()));
    Model copy;
    copy.files=m.files;
    check(copy.Load(file.wstring()) && copy.zones.at(id).files==zone.files);
    check(copy.zones.at(id).order==zone.order && copy.zones.at(5).order==m.zones.at(5).order);
    check(copy.zones.at(id).folded && copy.zones.at(id).Browse(1) && copy.zones.at(id).browse==0);
    std::ranges::reverse(copy.files);
    copy.Classify();
    for (size_t i=0;i<zone.files.size();++i)
        check(copy.files[copy.zones.at(id).files[i]].path==m.files[zone.files[i]].path);
    check(copy.RemoveZone(id) && copy.zones.at(3).files.size()==3);
    check(copy.AddZone(L"新建")==id && copy.zones.at(id).order==ZoneOrder{});
    // 删除自动分区后，“其他”接收原有和新增项目，恢复时尊重期间的手动调整。
    const auto title=copy.zones.at(3).title=L"资料";
    const auto placement=copy.zones.at(3).placement=Box{38,125,332,258};
    check(copy.SetZoneOrder(3,{K::Modified,true}));
    check(copy.MergeCategory(3,true) && !copy.MergeCategory(3,true));
    check(!copy.MergeCategory(otherZone,true) && !copy.MergeCategory(id,true));
    check(copy.zones.at(3).files.empty() && copy.zones.at(otherZone).files.size()==4);
    copy.files.push_back({L"new.doc",L"new.doc",L"文档",{},10,8,16});
    copy.Classify();
    check(copy.zones.at(otherZone).files.size()==5);
    check(!copy.Assign(L"new.doc",3) && copy.Assign(L"new.doc",id));
    check(copy.Save(file.wstring()) && copy.Load(file.wstring()));
    check(copy.zones.at(3).merged && copy.MergeCategory(3,false));
    const auto& restored=copy.zones.at(3);
    check(restored.title==title && restored.placement==placement && restored.order==ZoneOrder{K::Modified,true});
    check(restored.files.size()==3 && copy.zones.at(otherZone).files.size()==1 && copy.zones.at(id).files.size()==1);
    check(copy.files[restored.files.front()].name==L"Doc2.txt");
    Model empty;
    empty.autoZones=true;
    check(empty.MergeCategory(1,true) && empty.Zones().front().zone==otherZone);
    check(empty.MergeCategory(1,false) && empty.Zones().front().zone==1);
    // 在已使用的模型中重载旧格式，不留下已删除分区的归类或排序偏好。
    check(Model{}.Save(file.wstring()) && copy.Load(file.wstring()));
    check(!copy.zones.contains(id) && copy.assigned.empty() && copy.zones.at(5).order==ZoneOrder{});
    oldTop(file);
    resizedLayout(file);
    check(fs::remove(file));
}
