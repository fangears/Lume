#include "src/ZoneSnap.h"
#include <algorithm>
#include <cstdlib>
#include <source_location>
#include <stdexcept>

namespace {
using namespace lume;
void expect(bool ok,std::source_location loc=std::source_location::current()) {
    if (!ok) throw std::runtime_error("桌面分区吸附失败，第 "+std::to_string(loc.line())+" 行");
}

const Layout& find(const std::vector<Layout>& layouts,int id) {
    const auto it=std::ranges::find(layouts,id,&Layout::zone);
    expect(it!=layouts.end());
    return *it;
}
ZoneSnap begin(Model& m,int id,bool resize=false) {
    const auto layouts=m.Zones(true);
    ZoneSnap drag(m,find(layouts,id),resize);
    for (const auto& other:layouts) drag.Include(other);
    return drag;
}
void edges() {
    Model m;
    m.autoZones=true;
    m.width=1600;m.height=1000;
    const int id=m.AddZone(L"示例");
    auto& source=m.zones.at(id);
    const Box start=source.placement={60,100,300,200};
    auto& other=m.zones.at(1);
    other.placement={600,350,380,240};
    auto drag=begin(m,id);
    auto to=[&](int x,int y){return drag.Preview(x-start.x,y-start.y);};
    // 靠近时贴齐、轻微晃动保持吸附、主动拉开后恢复跟手。
    const Box left{286,350,300,200};
    expect(to(294,357)==left);
    expect(to(271,363)==left);
    expect(to(261,368)==Box{261,368,300,200});
    expect(to(302,354)==left); // 从内侧略微压过边线也能吸附。
    expect(to(320,395)==Box{320,395,300,200});
    expect(to(993,386)==Box{994,390,300,200});
    expect(to(608,145)==Box{600,136,300,200});
    expect(to(687,600)==Box{680,604,300,200});
    expect(to(291,700)==Box{291,700,300,200}); // 远处分区不干扰。
    expect(to(-500,-500)==Box{12,80,300,200});
    expect(to(5000,5000)==Box{1288,726,300,200});
    expect(source.placement==start);
    expect(!drag.Finish(m,true) && source.placement==start);

    other.placement={600,100,380,320};
    auto resize=begin(m,id,true);
    expect(resize.Preview(220,115)==Box{60,100,526,320});
    expect(resize.Preview(-500,-500)==Box{60,100,224,146});
    expect(resize.Preview(5000,5000)==Box{60,100,1528,826});
    expect(resize.Preview(0,0)==start && !resize.Finish(m,false));
    other.placement={60,520,420,200};
    source.offset=82;source.browse=7;
    auto cancel=begin(m,id,true);
    const auto sized=cancel.Preview(115,203);
    expect(sized==Box{60,100,420,406});
    source.offset=0;source.browse=-1;
    expect(!cancel.Finish(m,true) && source.offset==82 && source.browse==7);
    auto release=begin(m,id,true);
    expect(release.Preview(115,203)==sized && release.Finish(m,false));
    expect(source.placement==sized);

    // 下方邻居略靠右，此时贴齐它会压到右侧邻居，优先保留两边的安全间距。
    source.placement=start;
    other.placement={600,350,380,240};
    m.zones.at(m.AddZone(L"下方")).placement={302,564,300,200};
    expect(begin(m,id).Preview(242,250)==left);
}
void folded() {
    Model m;
    m.autoZones=true;
    const int id=m.AddZone(L"叠放");
    auto& source=m.zones.at(id);
    source.placement={70,120,300,354};
    m.zones.at(1).placement={500,320,300,300};
    source.folded=m.zones.at(1).folded=true;
    auto drag=begin(m,id);
    expect(drag.Preview(435,269)==Box{500,384,300,50});
    expect(drag.Finish(m,false) && source.placement==Box{500,384,300,354});
    auto lower=begin(m,id);
    const auto visible=lower.Preview(0,5000);
    expect(visible.bottom()==m.height-74 && visible.h==50);
    expect(lower.Finish(m,false) && find(m.Zones(),id).bounds==visible);
    source.folded=false;
    const auto open=find(m.Zones(),id).bounds;
    expect(open.h==354 && open.bottom()==m.height-74);
}
void automaticColumns(bool right) {
    Model m;
    m.autoZones=true;
    m.stageMode=true;
    m.stageDisplays={{nullptr,123,L"主屏"}};
    m.SetStagePosition(0,right?StageSide::Right:StageSide::Left);
    m.width=1600;m.height=1000;
    for (int i=0;i<22;++i)
        m.files.push_back({std::to_wstring(i),L"示例",std::wstring(categories[i<18?1:2]),{}});
    m.Classify();
    const int id=m.AddZone(L"项目");
    const Box start=m.zones.at(id).placement={550,710,472,146};
    const auto before=m.Zones(true);
    const Box first=find(before,1).bounds,second=find(before,2).bounds;
    expect(first.x==second.x && first.bottom()+zoneGap==second.y);
    // 复现文件夹和应用整列被挤下去的情况。两列仅剩 6 的间距，顶边也差了 5。
    const int x=right?first.right()+6:first.x-start.w-6;
    const int exact=right?first.right()+zoneGap:first.x-start.w-zoneGap;
    for (int dpi:{96,120,144,168,192,240}) {
        auto delta=[&](int d){return MulDiv(MulDiv(d,dpi,96),96,dpi);};
        auto drag=begin(m,id);
        auto preview=drag.Preview(delta(x-start.x),delta(first.y+5-start.y));
        expect(preview.x==exact && preview.y==first.y);
        const auto a=preview.pixels(dpi),b=first.pixels(dpi);
        expect(a.top==b.top && std::abs((right?a.left-b.right:b.left-a.right)-MulDiv(zoneGap,dpi,96))<=1);
        expect(drag.Finish(m,false));
        const auto after=m.Zones();
        expect(find(after,id).bounds==preview && find(after,1).bounds==first && find(after,2).bounds==second);
        expect(!m.zones.at(1).placement.w && !m.zones.at(2).placement.w);
        m.zones.at(id).placement=start;
    }
    // 自动分区移出时，已吸附的目标不能在松手瞬间跳到上一行。
    m.zones.at(id).placement={};
    const auto original=m.Zones(true);
    const auto third=find(original,id).bounds;
    auto drag=begin(m,2);
    const auto moved=drag.Preview(x-second.x,first.y+5-second.y);
    expect(moved.x==exact && moved.y==first.y);
    expect(drag.Finish(m,false));
    const auto settled=m.Zones(true);
    expect(find(settled,id).bounds==third && find(settled,1).bounds==first && find(settled,2).bounds==moved);
    expect(!m.zones.at(1).placement.w && m.zones.at(id).placement==third);
    m.Arrange();
    expect(m.Zones(true)==original);
    auto firstDrag=begin(m,1);
    expect(firstDrag.Preview(x-first.x,second.y+4-first.y).y==second.y);
    expect(firstDrag.Finish(m,false) && find(m.Zones(),2).bounds==second);

    // 明确拖到另一分区内部时不给它强制固定，保留自动避让。
    m.Arrange();
    auto cover=begin(m,id);
    cover.Preview(first.x-third.x,first.y+50-third.y);
    expect(cover.Finish(m,false));
    expect(!m.zones.at(1).placement.w && find(m.Zones(),1).bounds!=first);
}
void keepAdaptive() {
    Model m;
    m.autoZones=true;
    m.height=860;
    m.zones.at(1).folded=true;
    const int id=m.AddZone(L"叠放");
    m.zones.at(id).folded=true;
    const int anchor=m.AddZone(L"吸附目标"),last=m.AddZone(L"下方");
    const auto before=m.Zones(true);
    auto drag=begin(m,id);
    drag.Preview(-478,65);
    expect(drag.Finish(m,false));
    // 移走叠放标题后，固定下一行就够了。再下一行仍应随内容增减。
    expect(m.zones.at(anchor).placement==find(before,anchor).bounds);
    expect(!m.zones.at(last).placement.w && find(m.Zones(),last).bounds==find(before,last).bounds);
}
void limitedSpace() {
    Model m;
    m.autoZones=true;
    m.width=998;
    const int id=m.AddZone(L"项目");
    m.zones.at(id).placement={100,428,472,146};
    const auto neighbor=find(m.Zones(true),1).bounds;
    auto drag=begin(m,id);
    // 只剩 12 个逻辑像素的空间，优先保住分区大小与可见范围。
    const auto left=drag.Preview(-82,-344);
    expect(left==Box{12,80,472,146} && left.right()+12==neighbor.x);
    expect(drag.Finish(m,false));
    const auto settled=m.Zones();
    expect(find(settled,id).bounds==left && find(settled,1).bounds==neighbor);

    m.width=240;
    m.height=280;
    auto resize=begin(m,id,true);
    expect(resize.Preview(200,-200)==Box{12,80,216,126});
    expect(!resize.Finish(m,false));
}
}
void TestZoneSnap() {
    edges();
    folded();
    automaticColumns(false);
    automaticColumns(true);
    keepAdaptive();
    limitedSpace();
}
