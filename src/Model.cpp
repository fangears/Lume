#include "Model.h"
#include "TopPanels.h"
#include <algorithm>
#include <cmath>
#include "Services/StageManager.h"

namespace lume {
int Layout::Hit(int x, int y) const {
    for (int i = 0; i < static_cast<int>(buttons.size()); ++i) {
        const auto& b = buttons[i];
        if (b.action == Action::File && !viewport.contains(x,y)) continue;
        if (b.box.contains(x,y)) return i;
    }
    return -1;
}

void Model::PreserveFront(std::vector<WindowItem>& next,HMONITOR clicked,bool reset) const {
    // 键盘焦点是全局的，留在台前的窗口则每屏独立。不要给失焦的屏幕伪造活动标志。
    for (auto& item:next) {
        item.stillOnStage=false;
        if (item.isActive && !item.isMinimized) clicked=nullptr;
    }
    auto preserve=[&](HMONITOR screen) {
        if (!screen) return;
        WindowItem* first=nullptr;
        bool minimizing=false;
        for (auto& item:next) {
            if (item.monitor!=screen || !item.handle) continue;
            if (item.isMinimized) {
                minimizing|=item.isActive;
                continue;
            }
            if (item.isActive) return;
            if (!first) first=&item;
            // 桌面已获焦但收起请求尚未完成，暂时避免同一窗口既留在桌面又出现在侧栏。
            if (!reset && screen==clicked) item.stillOnStage=true;
        }
        if (!first || (!reset && screen==clicked)) return;
        const auto* old=reset?nullptr:FrontOn(screen);
        if (!old) {
            // 首次有窗口的屏幕或新虚拟桌面，快照已按系统堆叠顺序排列。
            // 同屏已有后台窗口时，不能因原前台刚刚关闭就随意隐藏另一个应用。
            if (!minimizing && (reset || std::ranges::none_of(windows,[&](const auto& item) {
                return item.monitor==screen && !item.isMinimized;
            }))) first->stillOnStage=true;
            return;
        }
        for (auto& item:next) {
            if (item.monitor==screen && item.handle==old->handle && item.processId==old->processId &&
                !item.isMinimized) {
                item.stillOnStage=true;
                break;
            }
        }
    };
    for (auto screen:displays) preserve(screen);
}

void Model::SetWindows(std::vector<WindowItem> next,std::vector<WindowItem> others) {
    windows = std::move(next);
    otherWindows=std::move(others);
    // 侧边栏用最近激活顺序，坞中已有的图标保持原位。
    std::erase_if(order, [&](auto h) {
        return std::ranges::none_of(windows,[h](auto& w){return w.handle==h;}) &&
               std::ranges::none_of(otherWindows,[h](auto& w){return w.handle==h;});
    });
    for (const auto* list:{&windows,&otherWindows})
        for (const auto& w:*list)
            if (std::ranges::find(order,w.handle)==order.end()) order.push_back(w.handle);
    // 被收起的窗口会沉到系统堆叠顺序底部，仍应留在“最近使用”首位。
    std::erase_if(recent,[&](HWND h){
        return std::ranges::none_of(windows,[&](auto& w){return w.handle==h && !w.isActive;});
    });
    for (const auto& w:windows) if (w.isActive) recent.insert(recent.begin(),w.handle);
    UpdatePrimaryDock();
}

bool Model::ApplicationsChanged(const std::vector<WindowItem>& next) const {
    // 切换焦点、窗口改名、移动到副屏、同应用开新窗口，都不需要重读通知区。
    auto added=[](const auto& a,const auto& b) {
        return std::ranges::any_of(a,[&](const auto& item){
            return std::ranges::none_of(b,[&](const auto& other){return SameApp(item,other);});
        });
    };
    return added(next,windows) || added(windows,next);
}

bool Model::OnScreen(const WindowItem& item,HMONITOR screen) const {
    if (displays.empty()) return true;
    const auto main=displays.front();
    return (item.monitor?item.monitor:main)==(screen?screen:main);
}
const WindowItem* Model::FrontOn(HMONITOR screen) const {
    // 退场动画只使用实际前台或本屏明确保留的前台，不能随意选中后台窗口。
    const WindowItem* visible=nullptr;
    for (const auto& w:windows) {
        if (w.isMinimized || !w.monitor || !OnScreen(w,screen)) continue;
        if (w.isActive) return &w;
        if (!visible && w.stillOnStage) visible=&w;
    }
    return visible;
}

bool Model::MinimizedInDock(const WindowItem& item) const {
    return item.isMinimized && !item.stageParked && showDock && (dockScreens || OnScreen(item,nullptr));
}

std::vector<int> Model::Applications(HMONITOR screen,HWND stack) const {
    const auto selected=stack?std::ranges::find(windows,stack,&WindowItem::handle):windows.end();
    std::vector<int> apps;
    apps.reserve(windows.size());
    auto add=[&](int index) {
        const auto& item=windows[index];
        if (!OnScreen(item,screen) || MinimizedInDock(item)) return;
        if (selected!=windows.end()) {
            if (SameStageCard(item,*selected) && std::ranges::find(apps,index)==apps.end()) apps.push_back(index);
            return;
        }
        const auto previous=std::ranges::find_if(apps,[&](int i){return SameStageCard(item,windows[i]);});
        if (previous==apps.end()) apps.push_back(index);
        else if (!item.snapGroup) {
            const auto& prior=windows[*previous];
            // 同一应用在前台时，仍须用一张卡片代表没有程序坞入口的已收起窗口。
            if ((item.stageParked && !prior.stageParked) ||
                (item.isMinimized && !prior.isMinimized && !prior.stageParked)) *previous=index;
        }
    };
    // 先按最近激活记录选择同屏代表，再补上本次启动后尚未激活的应用。
    for (auto handle:recent) {
        const auto it=std::ranges::find(windows,handle,&WindowItem::handle);
        if (it!=windows.end()) add(static_cast<int>(it-windows.begin()));
    }
    for (int i=0;i<static_cast<int>(windows.size());++i) add(i);
    return apps;
}

Box Model::BoardBounds() const {
    const int w=std::min(520,width-24);
    return {(width-w)/2,12,w,54};
}

Layout Model::Board() const {
    Layout out;
    out.bounds=BoardBounds();
    const int w=out.bounds.w;
    auto add=[&](Action action,int right,int size,const wchar_t* tip) {
        out.buttons.push_back({{w-right,9,size,36},action,0,tip});
    };
    add(Action::Close,46,36,L"返回应用  ·  Esc");
    add(Action::Menu,84,36,L"更多操作");
    if (w>=336) add(Action::Directory,122,36,L"在资源管理器中打开桌面");
    if (w>=416) add(Action::Arrange,160,36,L"自动排列分区");
    if (w>=336 && zones.size()<64) add(Action::NewZone,w>=416?264:226,96,L"新建分区");
    return out;
}

int Model::TrayWindow(int item) const {
    if (item<0 || size_t(item)>=trayItems.size()) return -1;
    const auto& file=trayItems[item].exePath;
    if (file.empty()) return -1;
    for (int i=0;i<static_cast<int>(windows.size());++i)
        if (!windows[i].exePath.empty() && !_wcsicmp(windows[i].exePath.c_str(),file.c_str())) return i;
    return -1;
}

HICON Model::TrayIcon(int index) const {
    if (index<0 || size_t(index)>=trayItems.size()) return nullptr;
    if (const auto icon=trayItems[index].icon) return icon;
    const auto window=TrayWindow(index);
    return window<0 || windows[window].genericIcon?nullptr:windows[window].icon;
}

std::wstring Model::BatteryTip() const {
    if (!battery.Visible()) return {};
    auto text=L"电量 "+std::to_wstring(battery.percent)+L"%";
    if (battery.charging) text+=L" · 正在充电";
    else if (battery.plugged) text+=battery.percent==100?L" · 已充满":L" · 已接通电源，未充电";
    else if (battery.percent<=20) text+=L" · 电量低";
    if (battery.saver) text+=L" · 节能模式";
    return text;
}

Layout Model::MenuBar() const {
    Layout out;
    out.bounds={0,-barHeight,width,barHeight};
    auto add=[&](int x,int span,Action action,int index,std::wstring tip) {
        out.buttons.push_back({{x,1,span,barHeight-2},action,index,std::move(tip)});
    };
    const auto active=std::ranges::find_if(windows,[](const auto& w) {return w.isActive && !w.isMinimized;});
    const auto index=active==windows.end() || overlay?-1:static_cast<int>(active-windows.begin());
    constexpr int compact=24,normal=28,batteryIcon=36;
    constexpr int base=7+34+12+36+60+8; // 左侧图标、间隔、控制中心、时间及两侧边距。
    const bool power=battery.Visible();
    const int spare=width-base;
    // 极窄的工作区仍保留电池图标、时间和托盘入口。
    const bool tight=power && spare<batteryIcon+compact;
    add(tight?0:7,34,Action::Windows,index,
        index<0 || active->isSettings?L"打开微光设置":L"当前应用的窗口");
    // 系统折叠偏好仅决定排列优先级。刚好放得下时不为箭头浪费一格。
    std::vector<int> visible;
    visible.reserve(trayItems.size());
    for (bool overflow:{false,true})
        for (int i=0;i<static_cast<int>(trayItems.size());++i)
            if (trayItems[i].overflow==overflow && TrayIcon(i)) visible.push_back(i);
    const int total=static_cast<int>(visible.size());
    // 先收紧间隔，再把长日期缩成时间。保证宽度增加时能看到的应用不会反而变少。
    const int left=out.buttons.front().box.right()+(tight?0:12);
    const int control=tight?28:36,shortTime=tight?54:60;
    // 百分比按三位数预留固定宽度。始终优先保留至少一个后台入口。
    const bool iconOnly=power && spare<batteryFullWidth+(total?compact:0);
    const int batteryWidth=!power?0:iconOnly?batteryIcon:batteryFullWidth;
    const int edge=width-(tight?5:8)-control-batteryWidth;
    const int timeWidth=width>=500 && (edge-left-158)/compact>=total?158:shortTime;
    const int x=edge-timeWidth;
    const int available=std::max(0,x-left);
    const int capacity=iconOnly?std::min(1,available/compact):available/compact;
    const int step=total?std::clamp(available/total,compact,normal):normal;
    const bool folded=total>capacity;
    const int count=folded?std::max(0,capacity-1):total;
    out.count=total;
    out.maxOffset=total-count;
    if (folded && capacity) add(x-step*(count+1),step,Action::TrayMore,0,L"其余后台应用");
    for (int n=0;n<count;++n) {
        const auto item=visible[n];
        add(x-step*(count-n),step,Action::Tray,item,trayItems[item].tooltip);
    }
    if (power) add(x,batteryWidth,Action::Battery,0,BatteryTip());
    add(x+batteryWidth,control,Action::Control,0,L"控制中心");
    add(x+batteryWidth+control,timeWidth,Action::Clock,0,L"日历");
    return out;
}

Layout Model::TrayPanel(int row) const {
    const auto bar=MenuBar();
    const auto arrow=std::ranges::find(bar.buttons,Action::TrayMore,&Button::action);
    if (arrow==bar.buttons.end() || width<70 || height<70) return {};
    std::vector<int> items;
    for (const bool folded:{false,true}) {
        for (int i=0;i<static_cast<int>(trayItems.size());++i) {
            if (trayItems[i].overflow!=folded || !TrayIcon(i)) continue;
            if (std::ranges::none_of(bar.buttons,[&](const auto& b) {
                return b.action==Action::Tray && b.index==i;
            })) items.push_back(i);
        }
    }
    if (items.empty()) return {};
    Layout out;
    constexpr int step=36,pad=7;
    out.count=static_cast<int>(items.size());
    out.columns=std::min({out.count,6,(width-28)/step});
    const int rows=(out.count+out.columns-1)/out.columns;
    const int shown=std::min(rows,(height-28)/step);
    out.maxOffset=rows-shown;
    out.offset=std::clamp(row,0,out.maxOffset);
    const int w=out.columns*step+2*pad,h=shown*step+2*pad;
    out.bounds={std::clamp(arrow->box.x+arrow->box.w/2-w/2,6,width-w-6),6,w,h};
    for (int i=0;i<shown*out.columns;++i) {
        const int index=out.offset*out.columns+i;
        if (index>=out.count) break;
        const auto slot=items[index];
        out.buttons.push_back({{pad+i%out.columns*step,pad+i/out.columns*step,step,step},
            Action::Tray,slot,trayItems[slot].tooltip});
    }
    return out;
}

Layout Model::Control() const { return ControlPanel(*this); }

Layout Model::Downloads(int center) const {
    Layout l;
    const int w=std::min(350,width-20);
    const int rows=std::min(std::clamp((height-142)/46,1,8),static_cast<int>(downloads.size()));
    const int h=94+46*std::max(1,rows);
    l.bounds={std::clamp(center-w/2,10,width-w-10),std::max(6,height-29-h),w,h};
    l.buttons.push_back({{w-45,8,34,32},Action::Close,0,L"收起下载叠放"});
    for (int i=0;i<rows;++i)
        l.buttons.push_back({{9,46+i*46,w-18,44},Action::RecentFile,i,downloads[i].name});
    l.buttons.push_back({{10,h-41,w-20,34},Action::DownloadsFolder,0,L"在资源管理器中打开下载"});
    return l;
}

StageSide Model::StagePosition(size_t i) const {
    if (i>=stageDisplays.size()) return StageSide::Auto;
    const auto it=stageSides.find(stageDisplays[i].key);
    return it!=stageSides.end()?it->second:StageSide::Auto;
}

bool Model::SetStagePosition(size_t i,StageSide side) {
    if (i>=stageDisplays.size() || !stageDisplays[i].key || StagePosition(i)==side) return false;
    const auto key=stageDisplays[i].key;
    if (side==StageSide::Auto) stageSides.erase(key);
    else if (side==StageSide::Left || side==StageSide::Right) stageSides.insert_or_assign(key,side);
    else return false;
    return true;
}

// 只计算真正接壤的竖边。上下摆放、仅角点相接或分辨率不同均按物理屏幕坐标判断。
int Model::SharedEdge(size_t i,bool right) const {
    if (i>=stageDisplays.size()) return 0;
    const auto& a=stageDisplays[i].bounds;
    if (IsRectEmpty(&a)) return 0;
    int total=0;
    for (const auto& display:stageDisplays) {
        const auto& b=display.bounds;
        if (IsRectEmpty(&b) || (right?a.right!=b.left:a.left!=b.right)) continue;
        total+=std::max(0L,std::min(a.bottom,b.bottom)-std::max(a.top,b.top));
    }
    return total;
}

bool Model::StageOnRight(size_t i) const {
    const auto side=StagePosition(i);
    if (side!=StageSide::Auto) return side==StageSide::Right;
    return SharedEdge(i,false)>SharedEdge(i,true);
}

POINT Layout::RailPosition(RECT band,int dpi,double shown) const {
    const auto r=bounds.pixels(dpi);
    const auto visible=std::lround((r.right-r.left)*std::clamp(shown,0.,1.));
    return {rightRail?band.right-visible:band.left+visible-(r.right-r.left),band.top+r.top};
}

Box PreviewArea(Box card,bool right) {
    if (card.w<=0 || card.h<=0) return {};
    const int inset=std::min(10,card.w/3),width=std::max(1,card.w-14);
    return {right?card.right()-inset-width:card.x+inset,card.y+std::min(2,card.h/4),
            width,std::max(1,card.h-14)};
}

Box BadgeArea(Box card,bool right) {
    const int size=std::min({30,card.w,card.h});
    if (size<=0) return {};
    const int inset=std::min(1,card.w-size);
    return {right?card.right()-inset-size:card.x+inset,card.bottom()-size-std::min(1,card.h-size),size,size};
}

Layout Model::Rail(bool expanded,HMONITOR screen,int availableHeight,int offset,HWND foregroundOverride,HWND stack) const {
    Layout out;
    out.collapsed=!expanded;
    if (!stageMode || availableHeight<=0) return out;
    const auto display=screen?std::ranges::find(stageDisplays,screen,&StageDisplay::screen):stageDisplays.begin();
    const auto index=static_cast<size_t>(display-stageDisplays.begin());
    out.rightRail=StageOnRight(index);
    if (stack && std::ranges::none_of(windows,[&](const auto& w) {
        return w.handle==stack && !w.snapGroup && OnScreen(w,screen) && !MinimizedInDock(w);
    })) stack=nullptr;
    auto apps=Applications(screen,stack);
    out.membersOnly=stack!=nullptr;
    // 切换目标即便已最小化，也按即将恢复处理。目标已消失时沿用真实前台。
    auto foreground=foregroundOverride
        ?std::ranges::find(windows,foregroundOverride,&WindowItem::handle):windows.end();
    // 在别屏预测切换时，本屏原有的前台和仍在收起的窗口均保持不变。
    if (foreground!=windows.end() && !OnScreen(*foreground,screen)) {
        foreground=windows.end();
        foregroundOverride=nullptr;
    }
    if (foreground==windows.end()) {
        foreground=std::ranges::find_if(windows,[&](const auto& item) {
            return item.isActive && !item.isMinimized && OnScreen(item,screen);
        });
    }
    // 分屏中任一成员在台前时整组退出侧栏。普通应用单独挑选后仍被收起的兄弟窗口要继续有入口。
    auto covered=[&](int i,const WindowItem& front) {
        const auto& w=windows[i];
        return SameStageCard(w,front) && (w.snapGroup || foregroundOverride || (!w.stageParked && !w.isMinimized));
    };
    if (foreground!=windows.end() && OnScreen(*foreground,screen))
        std::erase_if(apps,[&](int i){return covered(i,*foreground);});
    if (!foregroundOverride) {
        for (const auto& front:windows)
            if (front.stillOnStage && !front.isMinimized && OnScreen(front,screen))
                std::erase_if(apps,[&](int i){return covered(i,front);});
    }
    out.count=static_cast<int>(apps.size());
    if (!out.count) return out;

    constexpr int cardWidth=174,gap=6;
    const int cardHeight=std::min(110,availableHeight);
    const int capacity=1+(availableHeight-cardHeight)/(cardHeight+gap);
    const int show=std::min(capacity,out.count);
    const int h=show*cardHeight+(show-1)*gap;
    out.maxOffset=out.count-show;
    out.offset=std::clamp(offset,0,out.maxOffset);
    if (!expanded) {
        // 感应范围与后台窗口数无关。避开顶部按钮和底角，在两屏交界处略微加宽。
        const int margin=std::min(36,availableHeight/10);
        out.bounds={0,margin,SharedEdge(index,out.rightRail)?10:6,availableHeight-2*margin};
        return out;
    }

    out.bounds={0,(availableHeight-h)/2,cardWidth+6,h};
    out.viewport={out.rightRail?0:6,0,cardWidth,h};
    out.buttons.reserve(show);
    for (int row=0;row<show;++row) {
        const Box card{out.viewport.x,row*(cardHeight+gap),cardWidth,cardHeight};
        const auto app=apps[out.offset+row];
        const auto& item=windows[app];
        out.buttons.push_back({card,Action::Switch,app,stack?item.title:std::wstring{}});
        if (!stack && !item.snapGroup) {
            const int members=static_cast<int>(std::ranges::count_if(windows,[&](const auto& w) {
                return OnScreen(w,screen) && SameStageCard(w,item) && !MinimizedInDock(w) &&
                       !((w.isActive || w.stillOnStage) && !w.isMinimized && !foregroundOverride);
            }));
            out.buttons.back().stackSize=std::max(1,members);
            // 左栏向内借用预留区末端的空白，右栏原有边距足够。首张卡片与角标不移位。
            if (members>1 && !out.rightRail && cardHeight>=48) out.bounds.w=StageSpace::width;
        }
    }
    return out;
}
} // namespace lume
