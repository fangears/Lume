#include "SettingsView.h"
#include <algorithm>
#include <objidl.h>
#include <gdiplus.h>

namespace lume {
namespace {
using Option=SettingsView::Option;
using Page=SettingsView::Page;
constexpr const wchar_t* names[]={L"程序坞与顶栏",L"台前调度",L"桌面分区",L"调度中心",L"智能体",L"启动与更新"};
static_assert(std::size(names)==SettingsView::pageCount);
constexpr int screenHeight=58;
constexpr int appearanceHeight=56;
constexpr int dockSelectorHeight=46;
constexpr int groupTitleHeight=26,plainRowHeight=48,detailRowHeight=59;
struct DisplayRow {
    Box selector,space;
    explicit DisplayRow(Box area) {
        const int step=std::clamp((area.w-246)/3,44,60);
        space={area.right()-74,area.y,74,screenHeight};
        selector={space.x-12-3*step,area.y+(screenHeight-30)/2,3*step,30};
    }
};

struct UpdateAction {Option option;const wchar_t* label;};
UpdateAction updateAction(const UpdateStatus& u) {
    using enum UpdatePhase;
    switch (u.phase) {
    case Checking: return {Option::CancelUpdate,L"取消检查"};
    case Downloading: return {Option::CancelUpdate,L"取消下载"};
    case Available: return {Option::InstallUpdate,L"更新并重启…"};
    case Ready: return {Option::InstallUpdate,L"立即重启"};
    case Applying: return {Option::InstallUpdate,L"微光桌面即将重启"};
    case Failed: return {u.version.empty()?Option::CheckUpdate:Option::InstallUpdate,L"重试"};
    default: return {Option::CheckUpdate,L"检查更新"};
    }
}
std::wstring updateTitle(const UpdateStatus& u) {
    using enum UpdatePhase;
    switch (u.phase) {
    case Idle: return L"微光桌面";
    case Checking: return L"正在检查更新…";
    case Current: return u.ahead?L"当前版本较新":L"已是最新版本";
    case Available: return L"发现新版本 "+u.version;
    case Downloading: return L"正在下载 "+u.version;
    case Ready: return u.version.empty()?L"更新已准备就绪":L"版本 "+u.version+L" 已准备就绪";
    case Applying: return L"正在更新微光桌面…";
    case Failed: return u.version.empty()?L"检查更新失败":L"更新失败";
    }
    return {};
}
// 检查、下载和重启共用同一按钮位置，进度变化不会推移后面的控件。
struct UpdateCard {
    Box icon,title,version,detail,button;
    bool compact;
    explicit UpdateCard(Box b) {
        const int cx=b.x+b.w/2;
        compact=b.h<228;
        const int size=std::clamp((b.h-30)/3,44,84);
        const int gap=std::clamp((b.h-118)/8,6,20);
        const int titleH=compact?22:28,metaH=compact?18:22,bh=compact?30:35;
        const int inset=std::max(10,(b.h-size-gap-titleH-metaH-bh-1-40)/2);
        icon={cx-size/2,b.y+inset,size,size};
        title={b.x+12,icon.bottom()+gap,b.w-24,titleH};
        version={title.x,title.bottom()+1,title.w,metaH};
        button={cx-66,b.bottom()-inset-bh,132,bh};
        detail={b.x+15,version.bottom(),b.w-30,button.y-version.bottom()};
    }
};

// 按实际显示字体折行。特别长的路径可纵向滚动查看，复制时仍是一条完整命令。
std::vector<std::wstring> commandLines(std::wstring_view line,int span,int dpi,FontCache* shared) {
    std::vector<std::wstring> lines;
    std::optional<FontCache> local;
    auto& fonts=shared?*shared:local.emplace();
    HDC dc=CreateCompatibleDC(nullptr);
    const auto old=dc?SelectObject(dc,fonts.Get(MulDiv(13,dpi,96),false,false,false)):nullptr;
    while (!line.empty()) {
        const int n=static_cast<int>(std::min<size_t>(line.size(),256));
        int fit{};
        SIZE size{};
        if (!old || !GetTextExtentExPointW(dc,line.data(),n,MulDiv(span-4,dpi,96),&fit,nullptr,&size) || fit<1)
            fit=std::clamp(span/16,1,n);
        if (size_t(fit)<line.size()) {
            const auto split=line.substr(0,fit).find_last_of(L"\\ ");
            if (split!=line.npos && split>=size_t(fit/2)) fit=int(split)+1;
            if (IS_HIGH_SURROGATE(line[fit-1]) && IS_LOW_SURROGATE(line[fit])) fit+=fit==1?1:-1;
        }
        lines.emplace_back(line.substr(0,fit));
        line.remove_prefix(fit);
    }
    if (old) SelectObject(dc,old);
    if (dc) DeleteDC(dc);
    return lines;
}
struct AgentCard {
    Box button,before,command,after;
    int height{};
    explicit AgentCard(Box area,int lines) {
        const int h=area.w>=480?46:66;
        button={area.right()-140,area.y+14,124,34};
        before={area.x+18,button.bottom()+8,area.w-36,h};
        command={before.x,before.bottom()+8,before.w,18+std::max(1,lines)*21};
        after={before.x,command.bottom()+8,before.w,h};
        height=after.bottom()+15-area.y;
    }
};
}

void SettingsView::Arrange(const Model& m,int w,int h,int dpi,FontCache* fonts) {
    // 下载进度只影响绘制。避免重建相同的控件，也不打断用户按住的取消按钮。
    if (!setupMode && page==Page::Updates && width==w && height==h && rows.size()>=navCount && rows[int(page)].checked &&
        lastPhase_==UpdatePhase::Downloading && update.phase==lastPhase_ &&
        lastAutoStart_==autoStart && lastAutoStartError_==autoStartError) {
        for (auto& r:rows) if (r.option==Option::AutoUpdate) r.checked=update.automatic;
        return;
    }
    lastPhase_=update.phase;
    lastAutoStart_=autoStart;
    lastAutoStartError_=autoStartError;
    width=std::max(w,1);
    height=std::max(h,1);
    rows.clear();
    groups.clear();
    if (setupMode) {
        sidebar=0;
        const int margin=width>=640?36:20;
        const int span=std::max(1,std::min(560,width-2*margin));
        const int left=(width-span)/2;
        const int top=height<480?20:32;
        hero={left,top,span,height>=520?106:82};
        int y=hero.bottom()+18+groupTitleHeight;
        groups.push_back({{left,y,span,0},L"常用模块"});
        auto add=[&](Option kind,std::wstring name,std::wstring detail,bool on,bool enabled=true) {
            const int size=height<520?52:58;
            rows.push_back({{left,y,span,size},kind,0,std::move(name),std::move(detail),on,enabled});
            y+=size;
            groups.back().area.h+=size;
        };
        add(Option::Dock,L"显示底部程序坞",L"默认启用。关闭后恢复系统任务栏。",m.showDock);
        add(Option::SystemBar,L"隐藏系统任务栏",L"退出微光或关闭程序坞后自动恢复。",m.HideNativeTaskbar(),m.showDock);
        add(Option::Zones,L"显示桌面分区",L"默认关闭。按类型整理桌面图标，不移动原文件。",m.showZones);
        add(Option::Stage,L"开启台前调度",L"默认关闭。在屏幕侧栏按应用分组切换窗口。",m.stageMode);
        y+=18;
        const int buttonGap=12,buttonH=38,half=(span-buttonGap)/2;
        rows.push_back({{left,y,half,buttonH},Option::EnterSettings,0,L"进入详细设置"});
        rows.push_back({{left+half+buttonGap,y,span-half-buttonGap,buttonH},Option::FinishSetup,0,L"完成并开始使用"});
        y+=buttonH;
        limit=std::max(0,y+22-height);
        scroll=std::clamp(scroll,0,limit);
        if (focus>=int(rows.size()) || focus<0 || !rows[focus].enabled) focus=int(rows.size())-1;
        pressed=hot=-1;
        thumbOffset=-1;
        return;
    }
    sidebar=width>=762?196:width>=610?160:62;
    const int margin=width>=762?30:18;
    const int span=std::max(1,std::min(660,width-sidebar-2*margin));
    const int left=sidebar+(width-sidebar-span)/2;
    const int top=height<520?53:page==Page::Dock?61:69;
    hero={left,top,span,height>=590?126:height>=540?96:0};
    if (page==Page::Mission && hero.h) hero.h=std::clamp(height-486,76,126);
    if (page==Page::Stage && hero.h) hero.h=height>=590?104:84;
    // 小窗口也保留外观预览。优先缩短示意图，再让下方的管理入口滚动。
    if (page==Page::Zones) hero.h=height>=650?92:height>=590?64:height>=540?46:42;
    const bool shortDock=page==Page::Dock && height<648;
    const bool shortZones=page==Page::Zones && height<620;
    if (page==Page::Dock && hero.h) hero.h=std::clamp(height-(shortDock?537:565),52,96);
    const bool compact=page==Page::Dock || page==Page::Mission || shortZones;
    const int gap=height>=420 && !compact?22:shortZones?10:14;
    const int padding=compact || page==Page::Updates || page==Page::Agent?12:
                      height>=420 && (page!=Page::Zones || height>=650)?26:12;
    if (page==Page::Updates) {
        const bool note=!update.detail.empty() && update.phase!=UpdatePhase::Downloading;
        const int options=2*(gap+groupTitleHeight+detailRowHeight)+plainRowHeight+padding;
        hero.h=std::clamp(height-top-options,note?196:160,256);
    }
    // 常规和最小窗口保留首项的原位置，优先压缩各项间距。极矮屏再向上让出空间。
    const int navTop=std::clamp(height-55-pageCount*36,70,92);
    const int navStep=std::clamp((height-navTop-55)/pageCount,29,45);
    for (int i=0;i<pageCount;++i)
        rows.push_back({{10,navTop+i*navStep,sidebar-20,navStep-5},Option::Navigate,i,names[i],{},i==int(page)});
    rows.push_back({{10,height-52,sidebar-20,40},Option::Project,0,sidebar<180?L"GitHub 收藏":L"在 GitHub 收藏"});
    int y=hero.bottom()+(!hero.h?6:compact?12:22);
    auto group=[&](std::wstring title) {
        if (!groups.empty()) y+=gap;
        y+=groupTitleHeight;
        groups.push_back({{left,y,span,0},std::move(title)});
    };
    auto row=[&](Option kind,std::wstring name,std::wstring detail,bool on,bool enabled=true,int index=0) {
        const int size=(shortDock || shortZones)?(detail.empty()?34:48):
            compact?(detail.empty()?40:54):(detail.empty()?plainRowHeight:detailRowHeight);
        rows.push_back({{left,y,span,size},kind,index,std::move(name),std::move(detail),on,enabled});
        y+=size;
        groups.back().area.h+=size;
    };
    if (page==Page::Dock) {
        group(L"桌面栏");
        row(Option::Dock,L"显示底部程序坞",L"关闭后恢复系统任务栏。",m.showDock);
        row(Option::MenuBar,L"显示顶部状态栏",m.HideNativeTaskbar()?L"关闭后，系统信息移到程序坞右侧。":
            L"关闭后，可在系统任务栏查看时间和设备状态。",m.showMenuBar);
        row(Option::SystemBar,L"隐藏系统任务栏",{},m.HideNativeTaskbar(),m.showDock);
        group(L"程序坞与状态栏");
        // 背景选项和放大倍率共用左右边界，倍率开关保留独立命中区。
        const int right=left+span-17;
        const int step=std::clamp((span-152)/int(dockZoomLevels.size()),44,68);
        const int controls=step*int(dockZoomLevels.size())+52;
        Box segment{right-3*(controls/3),y+7,controls/3,32};
        for (auto style:{DockStyle::Transparent,DockStyle::Frosted,DockStyle::Opaque}) {
            const auto name=style==DockStyle::Transparent?L"全透明":style==DockStyle::Frosted?L"毛玻璃":L"不透明";
            rows.push_back({segment,Option::DockBackground,int(style),name,{},style==m.dockStyle,m.showDock || m.showMenuBar});
            segment.x+=segment.w;
        }
        y+=dockSelectorHeight;
        segment={right-controls,y+7,step,32};
        for (int zoom:dockZoomLevels) {
            rows.push_back({segment,Option::DockZoom,zoom,std::to_wstring(zoom)+L"%",{},zoom==m.dockZoom,m.showDock && m.dockMagnify});
            segment.x+=step;
        }
        rows.push_back({{right-49,y,66,dockSelectorHeight},Option::Magnify,0,L"悬停放大",{},m.dockMagnify,m.showDock});
        y+=dockSelectorHeight;
        groups.back().area.h+=2*dockSelectorHeight;
        row(Option::Screens,L"显示其他屏幕上的应用",{},m.dockScreens,m.showDock);
        row(Option::Desktops,L"显示其他虚拟桌面上的应用",{},m.dockDesktops,m.showDock);
        row(Option::Genie,L"最小化时使用神奇效果",{},m.genieEffect,m.showDock);
        row(Option::TabPreviews,L"浏览器标签页预览",span<450?L"点窗口预览中的“标签”切换。":
            L"点预览标题旁的“标签”切换页面。看过的小图仅留在内存中。",m.tabPreviews,m.showDock);
    } else if (page==Page::Mission) {
        group(L"快捷键");
        row(Option::MissionKey,L"摊开所有应用",span<450?L"包含最小化窗口。":L"查看当前桌面的全部应用窗口。",false,true,0);
        row(Option::MissionKey,L"摊开当前应用",span<450?L"只显示前台应用。":L"只查看前台应用的各个窗口。",false,true,1);
        y+=height<420?30:34;
        group(L"程序坞与触控板");
        row(Option::MissionPinned,L"在程序坞常驻调度中心图标",{},m.missionPinned);
        const wchar_t* gesture=L"散开显示所有窗口，收拢退出调度中心。";
        if (m.missionGestures) {
            using Device=TouchpadGesture::Status;
            if (touchpad==Device::NoDevice) gesture=L"未检测到触控板，连接后自动启用。";
            if (touchpad==Device::Unsupported) gesture=L"当前触控板未提供可用的四指数据。";
            if (touchpad==Device::Error) gesture=L"暂时无法监听，请关闭后重新开启。";
        }
        row(Option::MissionGestures,L"触控板四指手势",gesture,m.missionGestures);
        row(Option::MissionMotion,L"摊开窗口时播放动画",{},m.missionMotion);
        row(Option::TryMission,L"打开调度中心",{},false);
    } else if (page==Page::Stage) {
        group(L"窗口切换");
        row(Option::Stage,L"台前调度",span<450?L"单窗独立，分屏一起切换。":L"每个独立窗口各占一张卡片，分屏窗口一起收起和还原。",m.stageMode);
        row(Option::DesktopTap,L"点按桌面空白处收起窗口",{},m.parkOnDesktop,m.stageMode);
        row(Option::StageMotion,L"切换窗口时播放动画",{},m.stageAnimations,m.stageMode);
        group(L"显示器");
        for (int i=0;i<static_cast<int>(m.stageDisplays.size());++i) {
            const auto& display=m.stageDisplays[i];
            std::wstring label=display.label.empty()?L"屏幕 "+std::to_wstring(i+1):display.label;
            std::wstring dimensions;
            if (const auto dot=label.find(L'·');dot!=label.npos) {
                dimensions=label.substr(dot+1);
                dimensions.erase(0,dimensions.find_first_not_of(L' '));
                label.resize(dot);
                label.erase(label.find_last_not_of(L' ')+1);
            }
            if (span>=450) label+=m.StageOnRight(i)?L"  ·  右侧":L"  ·  左侧";
            const DisplayRow line({left,y,span,screenHeight});
            const int step=line.selector.w/3;
            auto rect=line.selector;
            rect.w=step;
            const bool canSet=m.stageMode && display.key!=0;
            for (const auto side:{StageSide::Auto,StageSide::Left,StageSide::Right}) {
                const auto title=side==StageSide::Auto?L"自动":side==StageSide::Left?L"左侧":L"右侧";
                rows.push_back({rect,Option::Position,i,title,{},m.StagePosition(i)==side,canSet,side});
                rect.x+=step;
            }
            auto space=line.space;
            const auto state=m.Reservation(i);
            if (state==ReservationState::Collapsed) dimensions=L"侧栏已收起";
            if (state==ReservationState::Unavailable) {
                dimensions=L"系统未预留空间";
                auto retry=space;
                retry.w=space.w/2;
                space.x+=retry.w;
                space.w-=retry.w;
                rows.push_back({retry,Option::RetryReserve,i,L"重试"});
            }
            const bool pending=state==ReservationState::Checking;
            const bool on=m.ReserveStage(i) && !pending && state!=ReservationState::Unavailable;
            rows.push_back({space,Option::Reserve,i,std::move(label),std::move(dimensions),on,canSet && !pending});
            y+=screenHeight;
            groups.back().area.h+=screenHeight;
        }
        if (m.stageDisplays.empty()) row(Option::Reserve,L"未检测到可配置的显示器",{},false,false);
        else y+=29;
    } else if (page==Page::Zones) {
        group(L"桌面显示");
        row(Option::Zones,L"显示桌面分区",L"按自己的习惯分组，文件保留在原位置。",m.showZones);
        row(Option::AutoZones,L"将未分配的文件按类型分区",{},m.autoZones,m.showZones);
        const int rowH=shortZones?44:appearanceHeight;
        const int step=std::clamp((span-110)/3,72,108);
        Box segment{left+span-16-3*step,y+(rowH-34)/2,step,34};
        for (auto style:{ZoneStyle::Frosted,ZoneStyle::Light,ZoneStyle::Dark}) {
            const auto label=style==ZoneStyle::Frosted?L"毛玻璃":style==ZoneStyle::Light?L"普通浅色":L"普通深色";
            rows.push_back({segment,Option::Appearance,int(style),label,{},m.zoneStyle==style});
            segment.x+=step;
        }
        y+=rowH;
        groups.back().area.h+=rowH;
        segment={left+span-16-3*step,y+(rowH-34)/2,step,34};
        for (auto density:{ZoneDensity::Auto,ZoneDensity::Standard,ZoneDensity::Compact}) {
            const auto label=density==ZoneDensity::Auto?L"自动":density==ZoneDensity::Standard?L"标准":L"紧凑";
            rows.push_back({segment,Option::ZoneDensity,int(density),label,{},m.zoneDensity==density});
            segment.x+=step;
        }
        y+=rowH;
        groups.back().area.h+=rowH;
        row(Option::Counts,L"在分区标题旁显示项目数量",{},m.zoneCounts,m.showZones);
        group(L"整理文件");
        row(Option::Manage,L"管理桌面分区",{},false);
        row(Option::NewZone,L"新建分区",{},false,m.zones.size()<64);
        row(Option::ArrangeZones,L"重置分区大小与排列",{},false);
    } else if (page==Page::Agent) {
        const int lineSpan=span-60;
        if (agentLineCommand_!=agent.command || agentLineSpan_!=lineSpan || agentLineDpi_!=dpi) {
            agentLines=commandLines(agent.command,lineSpan,dpi,fonts);
            agentLineCommand_=agent.command;
            agentLineSpan_=lineSpan;
            agentLineDpi_=dpi;
        }
        const int lines=static_cast<int>(agentLines.size());
        const int info=span>=500?128:164;
        const int cardHeight=AgentCard(hero,lines).height;
        const int spare=height-top-cardHeight-gap-groupTitleHeight-info-padding-16;
        hero.h=spare>=64?std::min(spare,108):0;
        y=hero.bottom()+(hero.h?16:6);
        const Box card{left,y,span,cardHeight};
        groups.push_back({card,{}});
        rows.push_back({AgentCard(card,lines).button,Option::CopyAgentPrompt,0,L"复制提示词",{},false,!agent.command.empty()});
        y=card.bottom();
        group(L"使用与隐私");
        groups.back().area.h=info;
        y+=info;
    } else {
        const bool enabled=update.phase!=UpdatePhase::Applying;
        const auto action=updateAction(update);
        groups.push_back({hero,{}});
        rows.push_back({UpdateCard(hero).button,action.option,0,action.label,{},false,enabled});
        y=hero.bottom();
        group(L"启动");
        const auto detail=!autoStart?L"无法读取启动项或已存在同名项。":
                          autoStartError?L"未能更改启动项，请检查权限后重试。":L"仅对当前账户生效。";
        row(Option::AutoStart,L"登录时自动启动微光桌面",detail,autoStart.value_or(false),enabled && autoStart.has_value());
        group(L"更新选项");
        row(Option::AutoUpdate,L"自动检查更新",L"每 24 小时检查一次，由你决定何时更新。",update.automatic,enabled);
        row(Option::ReleaseNotes,L"版本说明",{},false,enabled);
        group(L"初始化、重置与诊断");
        row(Option::OpenSetup,L"打开初始化向导",L"重新选择程序坞、桌面分区和台前调度组合。",false,enabled);
        row(Option::ResetDefaults,L"恢复默认设置",L"默认开启程序坞，关闭桌面分区和台前调度；保留常驻应用与归类。",false,enabled);
        row(Option::ResetAll,L"完全初始化微光",L"清除全部个人配置并回到初始状态，不改动桌面文件。",false,enabled);
        row(Option::ExportDiagnostics,L"导出脱敏诊断包",
            safeMode?L"当前处于安全模式（已暂停隐藏任务栏与调度）。导出日志与状态，默认不含原始转储。"
                    :L"导出近期结构化日志与状态（自动脱敏本机路径，默认不含原始转储）。",false,enabled);
    }
    limit=std::max(0,y+padding-height);
    scroll=std::clamp(scroll,0,limit);
    if (focus>=int(rows.size()) || (focus>=0 && !rows[focus].enabled)) focus=int(page);
    pressed=hot=-1;
    thumbOffset=-1;
}

int SettingsView::Hit(POINT client) const {
    if (client.x<0 || client.y<0 || client.x>=width || client.y>=height) return -1;
    const int fixed=NavRows();
    for (int i=0;i<static_cast<int>(rows.size());++i) {
        const auto& r=rows[i];
        if (r.enabled && r.area.contains(client.x,client.y+(i<fixed?0:scroll))) return i;
    }
    return -1;
}
bool SettingsView::Scroll(int amount) {
    const int next=std::clamp(scroll+amount,0,limit);
    if (scroll==next) return false;
    scroll=next;
    hot=pressed=-1;
    return true;
}
Box SettingsView::Scrollbar() const {
    if (!limit || height<33) return {};
    const int size=std::clamp(MulDiv(height-8,height,height+limit),24,height-9);
    return {width-9,4+MulDiv(height-size-8,scroll,limit),5,size};
}
bool SettingsView::Focus(int next) {
    if (rows.empty()) return false;
    const int n=static_cast<int>(rows.size()),step=next<focus?-1:1;
    for (int i=0;i<n;++i,next+=step) {
        int k=(next%n+n)%n;
        if (!rows[k].enabled) continue;
        focus=k;
        keyboard=true;
        if (k>=NavRows()) {
            const auto r=rows[k].area;
            if (r.y<scroll+12) Scroll(r.y-scroll-12);
            else if (r.bottom()>scroll+height-12) Scroll(r.bottom()-scroll-height+12);
        }
        return true;
    }
    return false;
}
} // namespace lume

namespace lume {
namespace {
using namespace Gdiplus;
constexpr DWORD accents[]={0xff087aff,0xff8261ee,0xff0da585,0xff2875a8,0xff5856d6,0xff617796};
static_assert(std::size(accents)==SettingsView::pageCount);
struct Caption {
    Box box;
    std::wstring text;
    int size;
    DWORD color;
    bool bold{},symbol{};
    UINT alignment{};
    bool wrap{};
};

struct Pencil {
    Graphics g;
    std::vector<Caption>& captions;
    explicit Pencil(HDC dc,int dpi,std::vector<Caption>& labels):g(dc),captions(labels) {
        g.ScaleTransform(dpi/96.f,dpi/96.f);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    }
    void text(Box b,std::wstring str,int size,DWORD ink,bool bold=false,bool symbol=false,bool center=false) {
        if (b.w>0 && !str.empty()) captions.push_back({b,std::move(str),size,ink,bold,symbol,UINT(center?DT_CENTER:DT_LEFT)});
    }
    static void shape(GraphicsPath& path,Box r,int radius) {
        const int d=std::min({radius*2,r.w,r.h});
        if (d<=0) {path.AddRectangle(Rect(r.x,r.y,r.w,r.h));return;}
        path.AddArc(r.x,r.y,d,d,180,90);
        path.AddArc(r.right()-d,r.y,d,d,270,90);
        path.AddArc(r.right()-d,r.bottom()-d,d,d,0,90);
        path.AddArc(r.x,r.bottom()-d,d,d,90,90);
        path.CloseFigure();
    }
    void fill(Box r,int radius,DWORD color,DWORD end=0) {
        if (r.w<=0 || r.h<=0) return;
        GraphicsPath path;
        shape(path,r,radius);
        if (end) {
            LinearGradientBrush brush(Point(r.x,r.y-1),Point(r.x,r.bottom()+1),Color(color),Color(end));
            g.FillPath(&brush,&path);
        } else {
            SolidBrush brush{Color(color)};
            g.FillPath(&brush,&path);
        }
    }
    void edge(Box r,int radius,DWORD color,float thickness=1.f) {
        GraphicsPath path;
        shape(path,r,radius);
        Pen pen{Color(color),thickness};
        g.DrawPath(&pen,&path);
    }
    void line(int x,int y,int tx,int ty,DWORD ink,float thickness=1.f) {
        Pen pen{Color(ink),thickness};
        pen.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
        g.DrawLine(&pen,x,y,tx,ty);
    }
    void dot(int x,int y,int r,DWORD ink) {
        SolidBrush brush{Color(ink)};
        g.FillEllipse(&brush,x-r,y-r,2*r,2*r);
    }
    void refreshArrow(int x,int y,int r,float stroke) {
        Pen pen(Color(0xffffffff),stroke);
        pen.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
        g.DrawArc(&pen,x-r,y-r,2*r,2*r,-27,297);
        const int a=(r+1)/2;
        g.DrawLine(&pen,x-a,y-r-a,x,y-r);
        g.DrawLine(&pen,x-a,y-r+a,x,y-r);
    }
    void externalLink(int x,int y,DWORD ink) {
        line(x-5,y+5,x+5,y-5,ink,1.6f);
        line(x-3,y-5,x+5,y-5,ink,1.6f);
        line(x+5,y+3,x+5,y-5,ink,1.6f);
    }
    void star(int x,int y) {
        const Point points[]={{x,y-10},{x+3,y-4},{x+10,y-3},{x+5,y+2},{x+6,y+9},
                              {x,y+6},{x-6,y+9},{x-5,y+2},{x-10,y-3},{x-3,y-4}};
        LinearGradientBrush gold(Point(x,y-11),Point(x,y+10),Color(0xffffe489),Color(0xffffb52c));
        Pen rim(Color(0xffd88a0d),1.2f);
        rim.SetLineJoin(LineJoinRound);
        g.FillPolygon(&gold,points,int(std::size(points)));
        g.DrawPolygon(&rim,points,int(std::size(points)));
    }
    void symbol(int index,int x,int y) {
        const DWORD ink=0xffffffff;
        switch (index) {
        case 0:
            edge({x-8,y-5,16,10},3,ink,1.6f);
            for (int dx:{-5,0,5}) fill({x+dx-1,y-2,3,5},1,ink);
            break;
        case 1:
            fill({x-3,y-6,10,12},2,ink);
            for (int dy:{-5,0,5}) fill({x-8,y+dy-1,3,3},1,ink);
            break;
        case 2:
            for (int dx:{-7,1}) for (int dy:{-7,1}) fill({x+dx,y+dy,6,6},2,ink);
            break;
        case 3:
            fill({x-8,y-6,7,13},2,ink);
            fill({x+1,y-6,7,5},1,ink);
            fill({x+1,y+1,7,6},1,ink);
            break;
        case 4:
            line(x-7,y-5,x-2,y,ink,2.f);
            line(x-2,y,x-7,y+5,ink,2.f);
            line(x+1,y+5,x+7,y+5,ink,2.f);
            break;
        case 5:
            refreshArrow(x,y,6,1.8f);
            break;
        }
    }
    void agentCard(Box area,const SettingsView& view,bool dark,DWORD ink) {
        using enum SettingsAgent::Feedback;
        const auto& agent=view.agent;
        const AgentCard card(area,int(view.agentLines.size()));
        const bool error=agent.command.empty() || agent.feedback==Failed;
        const DWORD warning=dark?0xffffbe75:0xffa14f08;
        const auto title=agent.command.empty()?L"未能获取程序路径":error?L"复制失败，请重试":
                         agent.feedback==Copied?L"已复制，可粘贴到对话中":L"发给智能体的提示词";
        text({card.before.x,card.button.y,card.button.x-card.before.x-8,card.button.h},title,15,error?warning:ink,true);
        captions.push_back({card.before,SettingsAgent::before,14,ink,false,false,DT_LEFT,true});
        fill(card.command,8,dark?0xff20232c:0xfff0f5fc);
        const DWORD code=dark?0xffadcfff:0xff174b85;
        if (agent.command.empty()) {
            text(card.command,L"请重新打开微光设置后重试。",13,warning,false,false,true);
        } else {
            int y=card.command.y+9;
            for (const auto& part:view.agentLines) {
                if (y>=view.height) break;
                if (y+21>0) text({card.command.x+12,y,card.command.w-24,21},part,13,code);
                y+=21;
            }
        }
        captions.push_back({card.after,SettingsAgent::after,14,ink,false,false,DT_LEFT,true});
    }
    void agentInfo(Box area,bool dark,DWORD ink,DWORD muted,DWORD separator) {
        const int h=area.h/2;
        line(area.x+16,area.y+h,area.right()-16,area.y+h,separator);
        auto note=[&](int y,const wchar_t* glyph,const wchar_t* title,const wchar_t* detail) {
            const Box icon{area.x+16,y+(h-32)/2,32,32};
            fill(icon,9,dark?0xff33435b:0xffeaf2ff);
            text(icon,glyph,17,dark?0xffa2c8ff:0xff215ba7,false,true,true);
            text({area.x+61,y+9,area.w-76,22},title,14,ink,true);
            captions.push_back({{area.x+61,y+31,area.w-76,h-38},detail,12,muted,false,false,DT_LEFT,true});
        };
        note(area.y,L"\uE7F4",L"需要本机执行权限",L"把提示词和需求发给能在这台电脑运行命令的智能体。复制不会执行命令。");
        note(area.y+h,L"\uE72E",L"只与可信的智能体分享",L"提示词含程序路径。查询结果可能包含桌面文件路径和窗口标题。");
    }
    void updateCard(Box area,const UpdateStatus& u,bool dark,DWORD ink,DWORD muted) {
        using enum UpdatePhase;
        const UpdateCard card(area);
        const auto r=card.icon;
        const auto phase=u.phase;
        const bool done=phase==Current || phase==Ready;
        const DWORD tint=done?0x0012ad83:phase==Failed?0x00fa903b:0x002b89ff;
        fill(area,13,tint|(dark?0x25000000:0x13000000),tint);
        const int x=r.x+r.w/2,y=r.y+r.h/2;
        dot(x,y,std::min(y-area.y-1,r.w*7/10),tint|0x0b000000);
        dot(x,y,r.w*3/5,tint|0x13000000);
        const auto saved=g.Save();
        g.TranslateTransform(REAL(r.x),REAL(r.y));
        g.ScaleTransform(r.w/84.f,r.h/84.f);
        fill({1,5,82,82},21,tint|0x30000000);
        fill({0,0,84,84},21,done?0xff39d7ad:phase==Failed?0xffffb551:0xff5bc6ff,
             done?0xff05a17e:phase==Failed?0xfff26234:0xff1266ec);
        edge({1,1,82,82},20,0x38ffffff,1.5f);
        constexpr DWORD white=0xffffffff;
        if (phase==Current) {
            line(21,42,36,57,white,6.f);
            line(36,57,63,28,white,6.f);
        } else if (phase==Failed) {
            line(42,21,42,47,white,6.f);
            dot(42,62,4,white);
        } else if (phase==Available || phase==Downloading) {
            line(42,19,42,51,white,5.f);
            line(28,38,42,52,white,5.f);
            line(56,38,42,52,white,5.f);
            line(23,63,61,63,white,5.f);
        } else {
            refreshArrow(42,44,22,5.f);
        }
        g.Restore(saved);
        text(card.title,updateTitle(u),card.compact?16:19,ink,true,false,true);
        const auto version=std::wstring(L"当前版本 ")+LUME_VERSION_TEXT+(u.installed?L"  ·  安装版":L"  ·  快捷版");
        text(card.version,version,card.compact?12:13,muted,false,false,true);
        if (phase==Downloading) {
            const int value=std::clamp(u.progress,0,100);
            const int w=std::min(268,card.detail.w-50);
            const int cy=card.detail.y+card.detail.h/2;
            const Box track{x-w/2-22,cy-3,w,6};
            fill(track,3,dark?0xff51555b:0xffdce4f1);
            fill({track.x,track.y,MulDiv(w,value,100),track.h},3,0xff258fff,0xff0878fa);
            text({track.right()+5,cy-9,44,18},std::to_wstring(value)+L"%",12,muted,false,false,true);
        } else if (!u.detail.empty()) {
            captions.push_back({card.detail,u.detail,13,muted,false,false,DT_CENTER,true});
        }
    }
    void art(DockArt& cache,Action action,int cx,int baseline,int size,int dpi) {
        const auto& tile=cache.Get(action,nullptr,dpi);
        Bitmap bmp(tile.size,tile.size,4*tile.size,PixelFormat32bppPARGB,
                   reinterpret_cast<BYTE*>(const_cast<Pixel*>(tile.full.data())));
        const float pad=size*.125f;
        const RectF r(cx-size*.5f-pad,baseline-size-pad,size+2*pad,size+2*pad);
        g.DrawImage(&bmp,r);
    }
    void demoWindow(int x,int y,int w,int h,DWORD ink) {
        fill({x,y+4,w,h},8,0x15072751);
        fill({x,y+2,w,h},8,0x19072751);
        fill({x,y,w,h},8,0xfffbfcff);
        for(int i=0;i<3;++i) dot(x+10+i*7,y+9,2,std::array<DWORD,3>{0xfff6766c,0xfff6be4d,0xff54cc86}[i]);
        fill({x+8,y+18,w/5,h-26},4,0xffe2eafb);
        const auto plot=x+15+w/5;
        fill({plot,y+18,w*2/5,4},2,ink);
        fill({plot,y+27,w/4,3},1,0xffd6def1);
        for (int i=0;i<6;++i) {
            int len=(h-42)*std::array<int,6>{3,5,4,8,6,10}[i]/10;
            fill({plot+i*(w*4/5-21)/6,y+h-9-len,(w*4/5-30)/6,len},2,ink);
        }
    }
    void zoneDemo(int center,int y,int h,const Model& m,bool dark) {
        const bool glass=m.zoneStyle==ZoneStyle::Frosted;
        const bool night=glass?dark:m.zoneStyle==ZoneStyle::Dark;
        const int x=center-116,t=y-h/2;
        const Box card{x,t,232,h};
        const DWORD ink=night?0xfff7fbff:0xff143043;
        fill({x,t+4,232,h},13,0x190e334b);
        fill({x,t+2,232,h},13,0x190e334b);
        if (glass) {
            // 仅绘制预览中的柔和底色和玻璃高光，无需读取桌面或模糊整个设置窗口。
            GraphicsPath pane;
            shape(pane,card,13);
            LinearGradientBrush tint(Point(x-1,t-1),Point(x+233,t+h+1),
                Color(night?0xff21556c:0xff89c8d4),Color(night?0xff286563:0xffabe5c9));
            g.FillPath(&tint,&pane);
            fill(card,13,0x4dffffff,0x200a456c);
            edge(card,13,0xb8ffffff);
        } else {
            fill(card,13,night?0xff272932:0xfffafbfe);
            edge(card,13,night?0xff494c56:0xffdfe5ea);
        }
        text({x+14,t+3,41,22},L"文件夹",12,ink,true);
        if (m.zoneCounts) {
            fill({x+57,t+7,18,14},7,night?0x32ffffff:0x170f2b42);
            text({x+57,t+6,18,16},L"5",10,ink,true,false,true);
        }
        for (int i=0;i<3;++i) dot(x+193+i*4,t+14,1,ink);
        line(x+212,t+15,x+215,t+12,ink,1.3f);
        line(x+215,t+12,x+218,t+15,ink,1.3f);
        line(x+13,t+28,x+219,t+28,night?0x39ffffff:0x260c2c44);
        const int cy=t+28+(h-28)/2-9;
        for (int i=0;i<5;++i) {
            const int cx=x+17+i*43;
            fill({cx,cy+1,26,20},3,0x220e3142);
            fill({cx,cy-2,12,8},2,0xffffdd70);
            fill({cx,cy+1,26,18},3,0xfff6b549);
            fill({cx+2,cy+3,22,4},1,0xfffeffff);
            fill({cx,cy+5,26,15},3,0xffffe587,0xffffb938);
        }
    }
    void banner(Box area,const SettingsView& view,const Model& m,DockArt& artCache,int dpi) {
        if (area.h<=0 || area.w<160) return;
        const auto page=view.page;
        const int x=area.x+area.w/2,y=area.y+area.h/2;
        const int s=int(page);
        const auto state=g.Save();
        GraphicsPath path;
        shape(path,area,15);
        g.SetClip(&path,CombineModeIntersect);
        constexpr DWORD start[]={0xff286ac9,0xff6656bf,0xff087980,0xff23427a,0xff4e4bb1,0xff3a5a8c},
                        end[]={0xff54daca,0xffd3a2eb,0xff78dab0,0xff26b4a7,0xff3eb6cf,0xff6ea8c9};
        static_assert(std::size(start)==SettingsView::pageCount && std::size(end)==SettingsView::pageCount);
        if (s<0 || s>=SettingsView::pageCount) {g.Restore(state);return;}
        LinearGradientBrush sky(Point(area.x-1,area.y-1),Point(area.right()+1,area.bottom()+1),Color(start[s]),Color(end[s]));
        g.FillPath(&sky,&path);
        auto wave=[&](int offset,DWORD color) {
            GraphicsPath p;
            p.AddBezier(area.x-1,y+offset,x-50,y+offset-116,x+10,y+offset+76,area.right()+1,y+offset-55);
            p.AddLine(area.right()+1,area.bottom()+1,area.x-1,area.bottom()+1);
            p.CloseFigure();
            SolidBrush b{Color(color)};
            g.FillPath(&b,&p);
        };
        wave(13,0x26ffffff);
        wave(30,0x400a2f68);
        wave(60,0x2910275c);
        if (page==Page::Dock) {
            const int b=area.bottom()-10,size=std::min(34,(area.h-22)/2);
            const int extra=m.dockMagnify?MulDiv(size,m.dockZoom-100,100):0;
            const int nearIcon=size+10+extra/2,farIcon=nearIcon+size+10;
            const int half=farIcon+size/2+13;
            const Box plate{x-half,b-size-13,2*half,size+18};
            if (m.dockStyle!=DockStyle::Transparent) {
                fill({plate.x,plate.y+3,plate.w,plate.h},16,0x2207224c);
                if (m.dockStyle==DockStyle::Frosted) {
                    fill(plate,16,view.dark?0xb22b3952:0xa5ffffff,view.dark?0x70324563:0x4de6f5ff);
                    edge(plate,16,view.dark?0x65e7f7ff:0xbde7f7ff);
                } else fill(plate,16,view.dark?0xff20242a:0xffe6ebf2);
            }
            const int divider=x+nearIcon/2+extra/4;
            line(divider,plate.y+8,divider,b-4,view.dark?0x66ffffff:0x550d395b);
            art(artCache,Action::Directory,x-farIcon,b-5,size,dpi);
            art(artCache,Action::Start,x-nearIcon,b-5,size+extra/4,dpi);
            art(artCache,Action::Mission,x,b-5-extra/6,size+extra,dpi);
            art(artCache,Action::Downloads,x+nearIcon,b-5,size,dpi);
            art(artCache,Action::Trash,x+farIcon,b-5,size,dpi);
            const Point arrow[]={{x+5,b-21},{x+5,b-1},{x+10,b-6},{x+14,b+2},{x+18,b},{x+14,b-8},{x+21,b-8}};
            SolidBrush cursor(Color(0xff162437));
            Pen rim(Color(0xffffffff),1.5f);
            rim.SetLineJoin(LineJoinRound);
            g.FillPolygon(&cursor,arrow,7);
            g.DrawPolygon(&rim,arrow,7);
        } else if (page==Page::Agent) {
            const int h=std::min(70,area.h-16),t=y-h/2;
            fill({x-98,t+3,130,h},9,0x320f1a40);
            fill({x-98,t,130,h},9,0xff304062,0xff192742);
            edge({x-98,t,130,h},9,0x80ffffff);
            for (int i=0;i<3;++i) dot(x-86+i*7,t+10,2,0xffc4d3ed);
            symbol(int(Page::Agent),x-78,y+6);
            fill({x-62,y+1,55,4},2,0xff6de4d4);
            fill({x-62,y+10,34,4},2,0xff9dbdf9);
            fill({x+5,y-18,92,40},11,0x290f1a40);
            fill({x+5,y-21,92,40},11,0xffffffff,0xffe6f4ff);
            dot(x+24,y-1,10,0xff139a80);
            line(x+19,y-1,x+23,y+3,0xffffffff,2.f);
            line(x+23,y+3,x+29,y-5,0xffffffff,2.f);
            fill({x+42,y-7,42,4},2,0xff5b69bb);
            fill({x+42,y+2,29,4},2,0xffb4c7ec);
        } else if (page==Page::Mission) {
            const int h=std::min(79,area.h-20);
            demoWindow(x-149,y-h/2+8,88,h-14,0xff50a1ed);
            edge({x-55,y-h/2-4,110,h+8},10,0xff94efff,2.5f);
            demoWindow(x-51,y-h/2,102,h,0xff18b09a);
            demoWindow(x+61,y-h/2+8,88,h-14,0xff9472e3);
        } else if (page==Page::Stage) {
            const int h=std::min(86,area.h-16);
            const auto* row=view.focus>=0 && view.focus<int(view.rows.size())?&view.rows[view.focus]:nullptr;
            const bool selected=row && (row->option==Option::Position || row->option==Option::Reserve);
            const bool right=m.StageOnRight(selected?row->index:0);
            if (m.stageMode) {
                const int side=x+(right?82:-120);
                for (int i=0;i<3;++i) {
                    const int t=y-h/2+i*h/3;
                    fill({side,t,38,h/3-4},4,0xeef5f7ff);
                    fill({side+3,t+4,10,h/3-12},2,0xffcbd8fa);
                    for (int j=0;j<2;++j) fill({side+16,t+5+j*5,18-j*6,2},1,0xff90a0d5);
                    fill({side+(right?31:-3),t+h/3-12,10,10},3,accents[i]);
                }
            } else fill({x-89,y-h/2-4,141,h},7,0x96e7e5ff);
            demoWindow(x-(m.stageMode?(right?98:49):64),y-h/2+1,147,h,0xff8264de);
        } else {
            zoneDemo(x,y,std::min(82,area.h-16),m,view.dark);
        }
        g.Restore(state);
    }
};
} // namespace

void SettingsView::Draw(HDC dc,int dpi,const Model& m,HICON logo,FontCache& fonts,DockPalette& palette) {
    const auto px=[dpi](int n){return MulDiv(n,dpi,96);};
    const DWORD ink=dark?0xfff5f5f7:0xff1b1c22,muted=dark?0xffb1b2b7:0xff63666e;
    const DWORD faint=dark?0xff848589:0xff898c95,separator=dark?0xff44454a:0xffe6e7ea;
    const DWORD blue=dark?0xff1484ff:0xff007aff;
    const bool compact=sidebar<100;
    auto shifted=[this](Box r) {r.y-=scroll;return r;};
    std::vector<Caption> labels;
    labels.reserve(12+rows.size()*2);
    {
        Pencil p(dc,dpi,labels);
        p.g.Clear(Gdiplus::Color(dark?0xff1f2024:0xfff6f6f8));
        if (setupMode) {
            const Box banner=shifted(hero);
            if (banner.bottom()>0) {
                p.fill(banner,15,0xff1b63c9,0xff11a89d);
                p.edge(banner,15,0x40ffffff);
                const int textX=banner.x+(logo?78:24);
                p.text({textX,banner.y+(banner.h>=96?18:11),banner.right()-textX-22,30},L"欢迎使用微光桌面",banner.h>=96?22:19,0xffffffff,true);
                p.captions.push_back({{textX,banner.y+(banner.h>=96?52:42),banner.right()-textX-22,banner.h-(banner.h>=96?60:48)},
                    L"默认仅启用底部程序坞。你可以按需开关常用模块，之后随时可在设置中调整。",13,0xebffffff,false,false,DT_LEFT,true});
            }
        } else {
            p.fill({-1,-1,sidebar+1,height+2},0,dark?0xff2a2c32:0xffe9edf5,dark?0xff26272c:0xffeff0f3);
            p.line(sidebar,0,sidebar,height,separator);
            if (!compact) {
                p.text({66,24,sidebar-70,23},L"微光桌面",16,ink,true);
                p.text({66,46,sidebar-70,17},LUME_VERSION_TEXT,12,muted);
            }
            const auto nav=static_cast<int>(page);
            p.text({hero.x,hero.y-56-scroll,hero.w,44},names[nav],23,ink,true);
            if (page!=Page::Updates && hero.bottom()>scroll) p.banner(shifted(hero),*this,m,palette.art,dpi);
        }
        for (const auto& group:groups) {
            const Box r=shifted(group.area);
            if (r.bottom()<-30 || r.y>height+28) continue;
            p.text({r.x+2,r.y-28,r.w-6,25},group.title,13,muted,true);
            if (!setupMode && page==Page::Mission && &group==&groups.front()) {
                const auto help=recording<0?(r.w>=458?L"点按快捷键后按下新组合。按退格键清除，按退出键取消。":
                                                     L"点按快捷键修改，退格清除，退出键取消。"):
                                    !keyError.empty()?keyError.c_str():L"按下组合键，或按退格键清除、退出键取消。";
                p.text({r.x+3,r.bottom()+7,r.w-6,22},help,12,keyError.empty()?muted:dark?0xffffbf63:0xffa45106);
            }
            if (!setupMode && page==Page::Stage && &group==&groups.back() && !m.stageDisplays.empty()) {
                const DisplayRow line(r);
                p.text({line.selector.x,r.y-28,line.selector.w,25},L"侧栏位置",13,muted,true,false,true);
                p.text({line.space.x,r.y-28,line.space.w,25},L"预留空间",13,muted,true,false,true);
                const auto help=r.w>=454?L"自动选择靠外的一侧。关闭预留后，最大化或全屏窗口可以覆盖侧栏。":
                                          L"关闭预留后，最大化或全屏窗口可以覆盖侧栏。";
                p.text({r.x+3,r.bottom()+7,r.w-6,22},help,12,muted);
            }
            p.fill({r.x,r.y+1,r.w,r.h},13,0x09000000);
            p.fill(r,13,dark?0xff2b2c30:0xffffffff);
            if (!setupMode && page==Page::Agent) {
                if (&group==&groups.front()) p.agentCard(r,*this,dark,ink);
                else p.agentInfo(r,dark,ink,muted,separator);
            } else if (!setupMode && page==Page::Updates) {
                if (&group==&groups.front()) p.updateCard(r,update,dark,ink,muted);
                else if (groups.size()>2 && &group==&groups[2]) {
                    const auto checked=update.checked.empty()?L"尚未检查":L"上次检查  "+update.checked;
                    p.captions.push_back({{r.x+80,r.y-28,r.w-82,25},checked,12,muted,false,false,DT_RIGHT});
                }
            }
            p.edge(r,13,dark?0xff38393d:0xffe1e2e6);
        }
        const int fixed=NavRows();
        for (int i=0;i<static_cast<int>(rows.size());++i) {
            const auto& row=rows[i];
            const bool side=i<fixed,over=hot==i && row.enabled,down=over && i==pressed;
            const auto r=side?row.area:shifted(row.area);
            if (r.y>=height || r.bottom()<=0) continue;
            const int y=r.y+r.h/2;
            if (row.option==Option::FinishSetup || row.option==Option::EnterSettings) {
                const bool primary=row.option==Option::FinishSetup;
                p.fill({r.x,r.y+1,r.w,r.h},9,0x14000000);
                p.fill(r,9,primary?blue:(dark?0xff36383f:0xffffffff));
                if (!primary) p.edge(r,9,dark?0xff4d505a:0xffd8dce4);
                if (over) p.fill(r,9,down?0x30000000:primary?0x20ffffff:0x14007aff);
                p.text(r,row.name,14,primary?0xffffffff:ink,true,false,true);
            } else if (row.option==Option::Project) {
                p.fill(r,9,dark?0xff35373d:0xcfffffff);
                p.edge(r,9,dark?0x21ffffff:0x140d1729);
                if (over) p.fill(r,9,down?0x30ffab18:0x18ffb52c);
                p.star(compact?sidebar/2:r.x+21,y);
                if (!compact) {
                    p.text({r.x+37,r.y,r.w-60,r.h},row.name,r.w<150?12:13,ink,r.w>=150);
                    p.externalLink(r.right()-17,y,muted);
                }
            } else if (side) {
                const int x=compact?sidebar/2:r.x+22;
                if (row.checked) p.fill(r,9,blue);
                if (over) p.fill(r,9,down?0x21000000:dark?0x19ffffff:0x0e0c1529);
                p.fill({x-13,y-12,26,25},7,row.checked?0x36ffffff:accents[i]);
                p.symbol(i,x,y);
                if (!compact) p.text({x+23,r.y,r.w-51,r.h},row.name,14,row.checked?0xffffffff:ink,row.checked);
                if (i==int(Page::Updates) && !row.checked &&
                    (update.phase==UpdatePhase::Available || update.phase==UpdatePhase::Ready)) {
                    const int dx=compact?x+12:r.right()-15,dy=compact?y-11:y;
                    if (compact) p.dot(dx,dy,6,dark?0xff282a30:0xffedf0f4);
                    p.dot(dx,dy,4,0xffff453a);
                }
            } else if (row.option==Option::CopyAgentPrompt) {
                const bool copied=agent.feedback==SettingsAgent::Feedback::Copied;
                p.fill(r,9,!row.enabled?separator:copied?0xff077c66:dark?0xff1168d5:0xff0068d8);
                if (over) p.fill(r,9,down?0x32000000:0x20ffffff);
                const DWORD color=row.enabled?0xffffffff:muted;
                const auto name=copied?L"已复制":agent.feedback==SettingsAgent::Feedback::Failed?L"重新复制":row.name.c_str();
                const int inset=copied?23:10;
                p.text({r.x+inset,r.y,26,r.h},copied?L"\uE73E":L"\uE8C8",15,color,false,true,true);
                p.text({r.x+inset+30,r.y,r.w-inset-34,r.h},name,14,color,true);
            } else if (!setupMode && page==Page::Updates && i==navCount) {
                const bool cancel=row.option==Option::CancelUpdate;
                if (row.enabled) {
                    p.fill({r.x,r.y+1,r.w,r.h},9,0x15000000);
                    p.fill(r,9,cancel?(dark?0xff4c5057:0xffeff0f4):blue);
                    if (cancel) p.edge(r,9,dark?0xff555963:0xffe0e3ea);
                    if (over) p.fill(r,9,down?0x32000000:cancel?0x16007aff:0x20ffffff);
                }
                p.text(r,row.name,14,!row.enabled?muted:cancel?ink:0xffffffff,row.enabled,false,true);
            } else if (row.option==Option::MissionKey) {
                const bool editing=recording==row.index;
                const bool unavailable=keyUnavailable[row.index];
                if (row.index) p.line(r.x+16,r.y,r.right()-16,r.y,separator);
                if (over || editing) p.fill({r.x+3,r.y+3,r.w-6,r.h-6},10,down?0x221181ff:0x0f1181ff);
                const auto key=editing?std::wstring(L"请按快捷键…"):m.missionKeys[row.index].Label();
                const int w=std::min(r.w-165,std::clamp(24+int(key.size())*8,134,213));
                const Box pill{r.right()-w-16,y-16,w,32};
                const int span=pill.x-r.x-24;
                p.text({r.x+17,y-22,span,24},row.name,14,ink);
                p.text({r.x+17,y+1,span,19},unavailable?L"组合不可用，请重设。":row.detail,12,
                    unavailable?(dark?0xffffbf63:0xffa45106):muted);
                p.fill(pill,8,editing?blue:dark?0xff393c42:0xfff3f6fc);
                p.edge(pill,8,over || editing?blue:dark?0xff53555b:0xffdce3ef);
                p.text(pill,key,key.size()>20?12:w<150?13:14,editing?0xffffffff:ink,true,false,true);
            } else if (row.option==Option::RetryReserve) {
                if (over) p.fill({r.x,y-15,r.w,30},8,down?0x221181ff:0x0f1181ff);
                p.text(r,row.name,13,blue,true,false,true);
            } else if (row.option==Option::Position || row.option==Option::Appearance ||
                       row.option==Option::ZoneDensity || row.option==Option::DockBackground ||
                       row.option==Option::DockZoom) {
                const bool appearance=row.option==Option::Appearance;
                const bool density=row.option==Option::ZoneDensity;
                const bool background=row.option==Option::DockBackground;
                const bool zoom=row.option==Option::DockZoom;
                const bool first=zoom?row.index==dockZoomLevels.front():
                                 row.option==Option::Position?row.side==StageSide::Auto:row.index==0;
                const int zoneRowH=(page==Page::Zones && height<620)?44:appearanceHeight;
                if ((appearance || density) && first) {
                    const auto group=groups.front().area;
                    p.line(group.x+16,y-zoneRowH/2,group.right()-16,y-zoneRowH/2,separator);
                    if (density) p.line(group.x+16,y+zoneRowH/2,group.right()-16,y+zoneRowH/2,separator);
                    p.text({group.x+17,y-12,r.x-group.x-24,24},appearance?L"分区外观":L"分区密度",14,ink);
                }
                if ((background || zoom) && first) {
                    const auto group=groups.back().area;
                    if (zoom) p.line(group.x+16,y-dockSelectorHeight/2,group.right()-16,y-dockSelectorHeight/2,separator);
                    p.text({group.x+17,y-12,r.x-group.x-24,24},background?L"两栏背景":L"悬停放大",14,
                           (m.showDock || (background && m.showMenuBar))?ink:faint);
                }
                if (first) p.fill({r.x,r.y,(zoom?int(dockZoomLevels.size()):3)*r.w,r.h},8,dark?0xff1e1f23:0xffedeef2);
                const Box segment{r.x+2,r.y+2,r.w-4,r.h-4};
                if (row.checked) {
                    p.fill({segment.x,segment.y+1,segment.w,segment.h},6,0x23000000);
                    p.fill(segment,6,dark?0xff53555c:0xffffffff);
                    p.edge(segment,6,dark?0xff65676e:0x10000000);
                }
                if (over) p.fill(segment,6,down?0x251181ff:0x101181ff);
                auto label=r;
                if (appearance && r.w>=88) {
                    const Box swatch{r.x+(r.w-(row.index==int(ZoneStyle::Frosted)?59:72))/2,y-7,14,14};
                    if (row.index==int(ZoneStyle::Frosted)) {
                        p.fill(swatch,4,0xffaceacf,0xff479cc1);
                        p.line(swatch.x+4,y-3,swatch.x+10,y-3,0xc4ffffff,1.2f);
                    } else p.fill(swatch,4,row.index==int(ZoneStyle::Light)?0xfffafbfe:0xff272932);
                    p.edge(swatch,4,dark?0x60ffffff:0x45182c48);
                    label.x+=20;
                    label.w-=20;
                }
                p.text(label,row.name,13,row.enabled?(row.checked?ink:muted):faint,row.checked,false,true);
            } else {
                const bool display=row.option==Option::Reserve && size_t(row.index)<m.stageDisplays.size();
                const bool startup=row.option==Option::AutoStart;
                const auto state=display?m.Reservation(row.index):ReservationState::Normal;
                const bool failed=state==ReservationState::Unavailable;
                if (display) {
                    auto area=groups.back().area;
                    area.y=r.y;
                    const DisplayRow line(area);
                    if (row.index) p.line(area.x+16,r.y,area.right()-16,r.y,separator);
                    const auto& monitor=m.stageDisplays[row.index].bounds;
                    const bool tall=monitor.bottom-monitor.top>monitor.right-monitor.left;
                    const int cx=area.x+33,w=tall?19:34,h=tall?32:22;
                    const Box frame{cx-w/2,y-h/2-1,w,h};
                    p.fill(frame,4,row.enabled?0xff8871df:0xff9397aa,row.enabled?0xff567cda:0xff74798b);
                    p.line(cx,y+h/2-1,cx,y+h/2+2,muted,2.f);
                    p.line(cx-5,y+h/2+3,cx+5,y+h/2+3,muted,1.4f);
                    p.fill({m.StageOnRight(row.index)?frame.right()-6:frame.x+3,frame.y+3,3,h-6},2,0xf6ffffff);
                    const int textX=area.x+61,span=line.selector.x-textX-4;
                    p.text({textX,y-(row.detail.empty()?12:21),span,23},row.name,14,row.enabled?ink:faint);
                    const auto detail=failed?(dark?0xffffbf63:0xffa45106):(row.enabled?muted:faint);
                    p.text({textX,y+1,span,19},row.detail,12,detail);
                } else if (i>fixed && rows[i-1].area.bottom()==row.area.y)
                    p.line(r.x+16,r.y,r.right()-16,r.y,separator);
                if (over) p.fill({r.x+3,r.y+3,r.w-6,r.h-6},10,down?0x221181ff:0x0f1181ff);
                const bool action=row.option==Option::Manage || row.option==Option::NewZone ||
                    row.option==Option::ArrangeZones || row.option==Option::TryMission ||
                    row.option==Option::ReleaseNotes || row.option==Option::OpenSetup ||
                    row.option==Option::ResetDefaults || row.option==Option::ResetAll ||
                    row.option==Option::ExportDiagnostics;
                if (!display && row.option!=Option::Magnify) {
                    const int span=r.w-(action?55:86);
                    const DWORD titleInk=!row.enabled?faint:row.option==Option::ResetAll?(dark?0xffff7d75:0xffc62828):ink;
                    p.text({r.x+17,y-(row.detail.empty()?12:22),span,24},row.name,14,titleInk);
                    const auto detail=startup && (!autoStart || autoStartError)?(dark?0xffffbf63:0xffa45106):row.enabled?muted:faint;
                    p.text({r.x+17,y+1,span,19},row.detail,12,detail);
                }
                if (startup && !autoStart) {
                    p.text({r.right()-66,r.y,60,r.h},L"不可用",13,muted,false,false,true);
                } else if (failed) {
                    p.text(r,L"关闭",13,muted,false,false,true);
                } else if (state==ReservationState::Checking) {
                    p.text(r,L"确认中",12,muted,false,false,true);
                } else if (row.option==Option::ReleaseNotes) {
                    p.externalLink(r.right()-28,y,row.enabled?muted:faint);
                } else if (action) {
                    const int x=r.right()-23;
                    p.line(x,y-4,x+4,y,row.enabled?muted:faint,1.8f);
                    p.line(x,y+4,x+4,y,row.enabled?muted:faint,1.8f);
                } else {
                    const int x=r.right()-55;
                    const DWORD track=row.checked?(row.enabled?blue:(dark?0xff365077:0xffa9cefa)):
                        (dark?0xff5f6065:0xffc8cad0);
                    p.fill({x,y-11,38,22},11,track);
                    const int center=x+(row.checked?27:11);
                    p.dot(center,y+1,9,0x36000000);
                    p.dot(center,y,9,row.enabled?0xffffffff:dark?0xffa9abb3:0xffeaecef);
                }
            }
            if (i==focus && keyboard && ((!setupMode && (page==Page::Updates || page==Page::Agent) && i==navCount) ||
                                         row.option==Option::FinishSetup || row.option==Option::EnterSettings))
                p.edge({r.x-3,r.y-3,r.w+6,r.h+6},12,blue,2.f);
            else if (i==focus && keyboard)
                p.edge({r.x+2,r.y+2,r.w-4,r.h-4},9,side && row.checked?0xffcdeaff:blue,2.f);
        }
        if (limit) p.fill(Scrollbar(),2,dark?0x59ffffff:0x49000000);
    }
    const int state=SaveDC(dc);
    SetBkMode(dc,TRANSPARENT);
    for (const auto& label:labels) {
        const auto b=label.box;
        RECT bounds{px(b.x),px(b.y),px(b.right()),px(b.bottom())};
        SelectObject(dc,fonts.Get(px(label.size),label.bold,label.symbol,false));
        const auto c=label.color;
        SetTextColor(dc,RGB(c>>16,c>>8,c));
        if (label.wrap) {
            RECT size=bounds;
            DrawTextW(dc,label.text.c_str(),-1,&size,DT_CALCRECT|DT_WORDBREAK|DT_NOPREFIX);
            bounds.top+=std::max(0L,(bounds.bottom-size.bottom)/2);
        }
        DrawTextW(dc,label.text.c_str(),-1,&bounds,DT_NOPREFIX|DT_END_ELLIPSIS|label.alignment|
                  (label.wrap?DT_WORDBREAK|DT_EDITCONTROL:DT_SINGLELINE|DT_VCENTER));
    }
    if (logo && logoSize_!=px(40)) {
        logoSize_=px(40);
        logo_.reset(static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1),
                                                   IMAGE_ICON,logoSize_,logoSize_,LR_DEFAULTCOLOR)));
    }
    if (logo) {
        if (setupMode) {
            const Box banner=shifted(hero);
            if (banner.bottom()>0 && banner.y<height)
                DrawIconEx(dc,px(banner.x+22),px(banner.y+(banner.h-40)/2),logo_?logo_.get():logo,px(40),px(40),0,nullptr,DI_NORMAL);
        } else DrawIconEx(dc,px(compact?11:17),px(23),logo_?logo_.get():logo,px(40),px(40),0,nullptr,DI_NORMAL);
    }
    RestoreDC(dc,state);
}
} // namespace lume
