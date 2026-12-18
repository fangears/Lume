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
ZoneSnap begin(Model& m,int id,int hit) {
    const auto layouts=m.Zones(true);
    ZoneSnap drag(m,find(layouts,id),hit);
    for (const auto& other:layouts) drag.Include(other);
    return drag;
}
ZoneSnap begin(Model& m,int id,bool resize=false) {
    return begin(m,id,resize?HTBOTTOMRIGHT:HTCAPTION);
}
struct Handle {int code,x,y;LPCWSTR cursor;};
const Handle handles[]{
    {HTLEFT,-1,0,IDC_SIZEWE},{HTRIGHT,1,0,IDC_SIZEWE},
    {HTTOP,0,-1,IDC_SIZENS},{HTBOTTOM,0,1,IDC_SIZENS},
    {HTTOPLEFT,-1,-1,IDC_SIZENWSE},{HTTOPRIGHT,1,-1,IDC_SIZENESW},
    {HTBOTTOMLEFT,-1,1,IDC_SIZENESW},{HTBOTTOMRIGHT,1,1,IDC_SIZENWSE}
};
void resizeHandles() {
    Model m;
    const auto zm=m.ZoneMetrics();
    const int id=m.AddZone(L"项目");
    auto& z=m.zones.at(id);
    m.files.push_back({L"1.txt",L"文件",L"文档"});
    expect(m.Assign(m.files.front().path,id));
    for (int width:{zm.minW,321,472}) {
        z.placement={40,160,width,146};
        const auto layout=find(m.Zones(),id);
        const int w=layout.bounds.w,h=layout.bounds.h;
        auto at=[&](int x,int y)->const Button& {
            const int i=layout.Hit(x,y);
            expect(i>=0);
            return layout.buttons[i];
        };
        expect(std::ranges::count(layout.buttons,Action::Resize,&Button::action)==8);
        for (const auto& b:layout.buttons) {
            const auto box=b.box;
            expect(&at(box.x+box.w/2,box.y+box.h/2)==&b);
        }
        for (const auto& [code,x,y,cursor]:handles) {
            // 圆角从内侧抓取。直边取最外一列或一行。
            const int inset=x && y?7:0;
            const auto& b=at(x<0?inset:x>0?w-1-inset:w/2,y<0?inset:y>0?h-1-inset:h/2);
            expect(b.action==Action::Resize && b.index==code && ZoneResizeCursor(code)==cursor);
        }
        expect(at(28,zm.header/2).action==Action::Move && at(w-20,zm.header-2).action==Action::Move);
        expect(at(w-8-zm.buttonSize/2,zm.header/2).action==Action::Fold &&
               at(w-10-zm.buttonSize-zm.buttonSize/2,zm.header/2).action==Action::Menu);
        expect(at(16,zm.header+2).action==Action::File && at(16,zm.header+2).index==0);
        z.folded=true;
        const auto folded=find(m.Zones(),id);
        const auto title=folded.Hit(4,zm.header/2);
        expect(folded.buttons.size()==3 && title>=0 && folded.buttons[title].action==Action::Move);
        z.folded=false;
    }
}
void resizeDirections(bool overlay) {
    Model m;
    m.width=1600;m.height=1000;m.overlay=overlay;
    const auto zm=m.ZoneMetrics();
    const int minH=zm.header+zm.row+zm.foot;
    const int id=m.AddZone(L"项目");
    auto& z=m.zones.at(id);
    const Box start{420,320,400,300};
    const auto area=m.ClampZone({0,0,m.width,m.height});
    for (const auto& [code,x,y,cursor]:handles) {
        z.placement=start;
        auto drag=begin(m,id,code);
        // 横向拖动竖边时，鼠标上下漂移不改变高度。拖上、下边时同理。
        expect(drag.Preview(x?0:300,y?0:-400)==start);
        const auto small=drag.Preview(-x*4000,-y*4000);
        expect(small.w==(x?zm.minW:start.w) && small.h==(y?minH:start.h));
        const auto large=drag.Preview(x*4000,y*4000);
        expect(large.x==(x<0?area.x:start.x) && large.right()==(x>0?area.right():start.right()));
        expect(large.y==(y<0?area.y:start.y) && large.bottom()==(y>0?area.bottom():start.bottom()));
        const auto resized=drag.Preview(39,-27);
        expect(resized==Box{start.x+(x<0?39:0),start.y-(y<0?27:0),start.w+39*x,start.h-27*y});
        for (const auto& b:{small,large,resized}) for (int dpi:{96,120,144,168,192,240}) {
            const auto from=start.pixels(dpi),to=b.pixels(dpi);
            if (x<=0) expect(from.right==to.right);
            if (x>=0) expect(from.left==to.left);
            if (y<=0) expect(from.bottom==to.bottom);
            if (y>=0) expect(from.top==to.top);
        }
        expect(z.placement==start && !drag.Finish(m,true) && z.placement==start);
        auto apply=begin(m,id,code);
        expect(apply.Preview(39,-27)==resized && apply.Finish(m,false));
        expect(z.placement==resized && find(m.Zones(),id).bounds==resized);
    }
    z.placement=start;
    auto up=begin(m,id,HTTOP);
    const auto snapped=up.Preview(-250,area.y+6-start.y);
    expect(snapped.y==area.y && snapped.bottom()==start.bottom() && snapped.x==start.x);
    expect(up.Finish(m,false) && find(m.Zones(),id).bounds==snapped);
    m.overlay=false;
    expect(find(m.Zones(),id).bounds.y==zoneGap);
}
void resizeNeighbors() {
    Model m;
    m.width=1600;m.height=1000;
    const int id=m.AddZone(L"项目");
    const auto start=m.zones.at(id).placement=Box{500,350,380,270};
    const auto left=m.zones.at(m.AddZone(L"左邻")).placement=Box{50,330,380,280};
    const auto above=m.zones.at(m.AddZone(L"上邻")).placement=Box{550,50,310,210};
    const int x=left.right()+zoneGap,y=above.bottom()+zoneGap;
    expect(begin(m,id,HTLEFT).Preview(-49,210)==Box{x,start.y,start.right()-x,start.h});
    expect(begin(m,id,HTTOP).Preview(260,-68)==Box{start.x,y,start.w,start.bottom()-y});
    auto corner=begin(m,id,HTTOPLEFT);
    const Box target{x,y,start.right()-x,start.bottom()-y};
    expect(corner.Preview(-49,-68)==target);
    expect(corner.Preview(-38,-58)==target); // 两个方向均有轻微抖动。
    expect(corner.Preview(-12,-12)==Box{488,338,392,282});
    expect(corner.Preview(-49,-68)==target && corner.Finish(m,false));
    expect(find(m.Zones(),id).bounds==target);
    // 另一列的顶边、另一行的左边也可对齐，未拖动的维度不跟随相邻分区。
    Model aligned;
    const int active=aligned.AddZone(L"示例");
    aligned.zones.at(active).placement=start;
    aligned.zones.at(aligned.AddZone(L"上方")).placement={445,100,430,236};
    aligned.zones.at(aligned.AddZone(L"左侧")).placement={210,295,276,250};
    expect(begin(aligned,active,HTLEFT).Preview(-49,120)==Box{445,350,435,270});
    expect(begin(aligned,active,HTTOP).Preview(120,-49)==Box{500,295,380,325});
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
    expect(to(-500,-500)==Box{12,zoneGap,300,200});
    expect(to(5000,5000)==Box{1288,726,300,200});
    expect(source.placement==start);
    expect(!drag.Finish(m,true) && source.placement==start);

    const auto zm=m.ZoneMetrics();
    other.placement={600,100,380,320};
    auto resize=begin(m,id,true);
    expect(resize.Preview(220,115)==Box{60,100,526,320});
    expect(resize.Preview(-500,-500)==Box{60,100,zm.minW,zm.header+zm.row+zm.foot});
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
    const int hdr=m.ZoneMetrics().header;
    const int id=m.AddZone(L"叠放");
    auto& source=m.zones.at(id);
    source.placement={70,120,300,354};
    m.zones.at(1).placement={500,320,300,300};
    source.folded=m.zones.at(1).folded=true;
    auto drag=begin(m,id);
    const int below=320+hdr+zoneGap;
    expect(drag.Preview(435,below-120+5)==Box{500,below,300,hdr});
    expect(drag.Finish(m,false) && source.placement==Box{500,below,300,354});
    auto lower=begin(m,id);
    const auto visible=lower.Preview(0,5000);
    expect(visible.bottom()==m.height-74 && visible.h==hdr);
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
    const Box start=m.zones.at(id).placement={550,710,m.ZoneMetrics().maxW,146};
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
void topInset() {
    for (const int width:{2560,1280,841,840,420,240}) for (const bool right:{false,true}) {
        Model m;
        m.autoZones=false;
        m.width=width;
        m.height=900;
        m.stageMode=true;
        m.stageDisplays={{nullptr,123,L"主屏"}};
        m.SetStagePosition(0,right?StageSide::Right:StageSide::Left);
        const int id=m.AddZone(L"示例");
        const int side=width>840?30:12,top=width>840?zoneGap:12;
        const auto first=find(m.Zones(),id).bounds;
        expect(first.y==top && (right?first.x:width-first.right())==side);
        expect(m.ClampZone({}).y==top && m.ClampZone({0,0,width,m.height}).bottom()==m.height-74);
        m.showMenuBar=m.showDock=false;
        expect(find(m.Zones(true),id).bounds==first);
        expect(m.ClampZone({0,0,width,m.height}).bottom()==m.height-12);
        for (int dpi:{96,120,144,168,192,240})
            expect(first.pixels(dpi).top==MulDiv(top,dpi,96));

        auto& z=m.zones.at(id);
        z.placement={first.x,300,first.w,first.h};
        auto drag=begin(m,id);
        expect(drag.Preview(0,top+6-300)==first);
        expect(drag.Preview(0,top+13-300)==first);
        expect(drag.Preview(0,top+20-300).y==top+20);
        expect(drag.Preview(0,-900)==first && drag.Finish(m,false));
        expect(z.placement==first && find(m.Zones(),id).bounds==first);
        z.folded=true;
        expect(find(m.Zones(),id).bounds.y==top);
        m.overlay=true;
        const int panelTop=m.Board().bounds.bottom()+zoneGap;
        expect(find(m.Zones(),id).bounds.y==panelTop && z.placement==first);
        m.overlay=false;
        expect(find(m.Zones(),id).bounds.y==top && z.placement==first);
    }
}
void manageZones() {
    Model m;
    m.autoZones=false;
    m.width=1600;
    m.height=900;
    const int fixed=m.AddZone(L"自定"),moving=m.AddZone(L"移动"),automatic=m.AddZone(L"自动");
    auto& a=m.zones.at(fixed);
    auto& b=m.zones.at(moving);
    const auto original=a.placement=Box{620,40,320,160};
    b.placement={80,330,300,146};
    const auto before=m.Zones(true);
    m.overlay=true;
    const int top=m.Board().bounds.bottom()+zoneGap;
    for (const auto& l:m.Zones()) expect(l.bounds.y>=top);
    expect(a.placement==original && !m.zones.at(automatic).placement.w);
    m.overlay=false;
    expect(m.Zones(true)==before);
    m.overlay=true;
    auto drag=begin(m,moving);
    expect(drag.Preview(20,-1000).y==top && drag.Finish(m,false));
    expect(find(m.Zones(),moving).bounds.y==top && a.placement==original);
    expect(!m.zones.at(automatic).placement.w);
    auto resize=begin(m,fixed,true);
    expect(resize.Preview(15,27).y==top && resize.Finish(m,false));
    m.overlay=false;
    expect(find(m.Zones(),moving).bounds==Box{100,zoneGap,300,146});
    expect(a.placement==Box{620,40,335,187} && find(m.Zones(),fixed).bounds==a.placement);
}
void manageStack() {
    Model m;
    m.autoZones=false;
    const int last=m.AddZone(L"末行"),first=m.AddZone(L"首行"),second=m.AddZone(L"叠放");
    const int separate=m.AddZone(L"旁列");
    m.zones.at(first).placement={480,zoneGap,320,146};
    m.zones.at(second).placement={480,zoneGap+146+zoneGap,320,146};
    m.zones.at(second).folded=true;
    m.zones.at(last).placement={480,m.zones.at(second).placement.y+m.ZoneMetrics().header+zoneGap,320,146};
    m.zones.at(separate).placement={80,150,320,146};
    const auto before=m.Zones();
    m.overlay=true;
    const auto editing=m.Zones();
    for (const auto& l:m.Zones(true)) expect(find(editing,l.zone).bounds==l.bounds);
    expect(find(editing,first).bounds.y==m.Board().bounds.bottom()+zoneGap);
    expect(find(editing,first).bounds.bottom()+zoneGap==find(editing,second).bounds.y);
    expect(find(editing,second).bounds.bottom()+zoneGap==find(editing,last).bounds.y);
    expect(find(editing,separate).bounds==find(before,separate).bounds);
    auto size=begin(m,last,true);
    expect(size.Preview(40,20).y==find(editing,last).bounds.y && size.Finish(m,false));
    m.overlay=false;
    for (const auto& l:m.Zones()) {
        auto expected=find(before,l.zone).bounds;
        if (l.zone==last) {expected.w+=40;expected.h+=20;}
        expect(l.bounds==expected);
    }
}
void limitedSpace() {
    Model m;
    m.autoZones=true;
    m.width=998;
    const int id=m.AddZone(L"项目");
    const auto neighbor=find(m.Zones(true),1).bounds;
    const int tightW=neighbor.x-24;
    m.zones.at(id).placement={100,428,tightW,146};
    auto drag=begin(m,id);
    // 只剩 12 个逻辑像素的空间，优先保住分区大小与可见范围。
    const auto left=drag.Preview(-82,neighbor.y+4-428);
    expect(left==Box{12,zoneGap,tightW,146} && left.right()+12==neighbor.x);
    expect(drag.Finish(m,false));
    const auto settled=m.Zones();
    expect(find(settled,id).bounds==left && find(settled,1).bounds==neighbor);

    m.width=240;
    m.height=280;
    const auto zm=m.ZoneMetrics();
    const int minH=zm.header+zm.row+zm.foot;
    m.zones.at(id).placement={12,0,216,minH};
    auto resize=begin(m,id,true);
    expect(resize.Preview(200,-200)==Box{12,12,216,minH});
    expect(!resize.Finish(m,false));
}
}
void TestZoneSnap() {
    resizeHandles();
    resizeDirections(false);
    resizeDirections(true);
    resizeNeighbors();
    edges();
    folded();
    automaticColumns(false);
    automaticColumns(true);
    keepAdaptive();
    topInset();
    manageZones();
    manageStack();
    limitedSpace();
}
