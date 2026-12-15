#include "Model.h"
#include "TopPanels.h"
#include "DockMotion.h"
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

void Model::PreserveFront(std::vector<WindowItem>& next,HMONITOR clicked) const {
    // 外壳、菜单或对话框取得焦点不等于原应用已经收起。
    if (std::ranges::any_of(next,[](const auto& w){return w.isActive && !w.isMinimized;})) return;
    for (auto& w:next) {
        if (w.isMinimized) continue;
        w.stillOnStage=(clicked && w.monitor==clicked) ||
            std::ranges::any_of(windows,[&](const auto& old){
                return (old.isActive || old.stillOnStage) && old.handle==w.handle &&
                       old.processId==w.processId && old.monitor==w.monitor && !old.isMinimized;
            });
    }
}

void Model::SetWindows(std::vector<WindowItem> next) {
    windows = std::move(next);
    // 侧边栏用最近激活顺序，坞中已有的图标保持原位。
    std::erase_if(order, [&](auto h) {
        return std::none_of(windows.begin(), windows.end(), [h](auto& w) { return w.handle == h; });
    });
    for (const auto& w : windows)
        if (std::find(order.begin(), order.end(), w.handle) == order.end()) order.push_back(w.handle);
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
    // 系统只有一个键盘焦点。点击另一块屏幕时，按那块屏幕的堆叠顺序选退场窗口。
    const WindowItem* visible=nullptr;
    for (const auto& w:windows) {
        if (w.isMinimized || !w.monitor || !OnScreen(w,screen)) continue;
        if (w.isActive) return &w;
        if (!visible || (w.stillOnStage && !visible->stillOnStage)) visible=&w;
    }
    return visible;
}

std::vector<int> Model::Applications(HMONITOR screen,bool stableOrder) const {
    std::vector<int> apps;
    apps.reserve(windows.size());
    auto add=[&](int index) {
        const auto& item=windows[index];
        if (!OnScreen(item,screen)) return;
        if (std::ranges::none_of(apps,[&](int i){return SameApp(item,windows[i]);}))
            apps.push_back(index);
    };
    // 先按最近激活记录选择同屏代表，再补上本次启动后尚未激活的应用。
    for (auto handle:recent) {
        const auto it=std::ranges::find(windows,handle,&WindowItem::handle);
        if (it!=windows.end()) add(static_cast<int>(it-windows.begin()));
    }
    for (int i=0;i<static_cast<int>(windows.size());++i) add(i);
    if (!stableOrder) return apps;
    // 程序坞继续使用原来的图标次序，只更新每个图标指向的最近窗口。
    auto slot=apps.begin();
    for (auto handle:order) {
        if (slot==apps.end()) break;
        const auto it=std::ranges::find(windows,handle,&WindowItem::handle);
        if (it==windows.end() || !OnScreen(*it,screen)) continue;
        const auto found=std::find_if(slot,apps.end(),[&](int i){return SameApp(*it,windows[i]);});
        if (found==apps.end()) continue;
        std::rotate(slot,found,found+1);
        ++slot;
    }
    return apps;
}

void Model::UpdatePrimaryDock() {
    primaryDock_=displays.empty()?nullptr:displays.front();
    dockApps=Applications(primaryDock_,true);
    explorer=-1;
    // 本屏没有资源管理器窗口时，保留打开目录的固定入口。
    std::erase_if(dockApps,[&](int index) {
        const auto& path=windows[index].exePath;
        const auto file=path.find_last_of(L"\\/")+1;
        if (_wcsicmp(path.c_str()+file,L"explorer.exe")) return false;
        explorer=index;
        return true;
    });
}

std::wstring Model::AppTip(int index) const {
    const auto& item=windows[index];
    const auto count=std::ranges::count_if(windows,[&](const auto& window) {
        return OnScreen(window,primaryDock_) && SameApp(item,window);
    });
    if (count<2) return item.appName;
    return item.appName+L"  ·  "+std::to_wstring(count)+L" 个窗口";
}

Layout Model::Board() const {
    Layout out;
    const int w=std::min(520,width-24);
    out.bounds={(width-w)/2,12,w,54};
    auto add=[&](Action action,int right,int size,const wchar_t* tip) {
        out.buttons.push_back({{w-right,9,size,36},action,0,tip});
    };
    add(Action::Close,46,36,L"返回应用  ·  Esc");
    add(Action::Menu,84,36,L"更多操作");
    if (w>=336) add(Action::Directory,122,36,L"在资源管理器中打开桌面");
    if (w>=416) add(Action::Arrange,160,36,L"自动排列分区");
    if (w>=336) add(Action::NewZone,w>=416?264:226,96,L"新建分区");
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

Layout Model::MenuBar() const {
    Layout out;
    out.bounds={0,-barHeight,width,barHeight};
    auto add=[&](int x,int span,Action action,int index,std::wstring tip) {
        out.buttons.push_back({{x,1,span,barHeight-2},action,index,std::move(tip)});
    };
    const auto active=std::ranges::find_if(windows,[](const auto& w) {return w.isActive && !w.isMinimized;});
    const auto index=active==windows.end() || overlay?-1:static_cast<int>(active-windows.begin());
    add(7,34,Action::Windows,index,index<0?L"微光菜单":L"当前应用的窗口");
    // 系统折叠偏好仅决定排列优先级。刚好放得下时不为箭头浪费一格。
    std::vector<int> visible;
    visible.reserve(trayItems.size());
    for (bool overflow:{false,true})
        for (int i=0;i<static_cast<int>(trayItems.size());++i)
            if (trayItems[i].overflow==overflow && TrayIcon(i)) visible.push_back(i);
    const int total=static_cast<int>(visible.size());
    // 先收紧间隔，再把长日期缩成时间。保证宽度增加时能看到的应用不会反而变少。
    constexpr int compact=24,normal=28;
    const int left=out.buttons.front().box.right()+12;
    const int edge=width-8-36;
    const int timeWidth=width>=500 && (edge-left-158)/compact>=total?158:60;
    const int x=edge-timeWidth;
    const int available=std::max(0,x-left);
    const int capacity=available/compact;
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
    add(x,36,Action::Control,0,L"控制中心");
    add(x+36,timeWidth,Action::Clock,0,L"日历");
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

namespace {
struct DockCapacity { int size, visible; };

// 留出相邻图标同时放大的空间。窄屏先压缩间距，再按页显示应用。
DockCapacity FitDock(int width, int count, int fixed) {
    const int preferred = width >= 580 ? 54 : 42;
    const int margin = std::min(width / 5, preferred * 2 + 8);
    const int space = width - margin - 44;
    const int normal = preferred - 4;
    const int all = space / (fixed + count);
    if (count <= 1 || all >= normal) return {std::clamp(all, 1, preferred), count};
    const int room = space - 48;
    int show = std::max(1, room / normal - fixed);
    if (show == 1 && room / (fixed + 2) >= 32) show = 2;
    show = std::min(show, count);
    const int size = (show == count ? space : room) / (fixed + show);
    return {std::clamp(size, 1, preferred), show};
}
} // namespace

Layout Model::Dock(double magnify,double peak) {
    Layout out;
    if (primaryDock_!=(displays.empty()?nullptr:displays.front())) UpdatePrimaryDock();
    const int count=static_cast<int>(dockApps.size());
    const bool large=width>=460;
    const auto [size,show] = FitDock(width,count,large?6:4);
    const bool arrows=count>show;
    out.maxOffset=count-show;
    out.offset=firstDock=std::clamp(firstDock,0,out.maxOffset);
    const int bottom=dockBottom?dockBottom:height;
    int x=10;
    auto add=[&](Action a,std::wstring tip,int index=0,int span=0) {
        if (!span) span=size;
        out.buttons.push_back({{x,2,span,56},a,index,std::move(tip)});
        x+=span;
    };
    if (explorer>=0) add(Action::Switch,L"资源管理器",explorer);
    else add(Action::Directory,L"资源管理器");
    add(Action::Start,L"开始菜单");
    if (large) add(Action::Board,shortcut?L"桌面分区  ·  Ctrl + Alt + D":L"桌面分区");
    add(Action::Rail,L"台前调度  ·  "+desktopName);
    x+=12;
    if (arrows) add(Action::Previous,L"上一项",0,24);
    for (int i=firstDock;i<firstDock+show;++i) {
        int index=dockApps[i];
        add(Action::Switch,AppTip(index),index);
    }
    if (arrows) add(Action::Next,L"下一项",0,24);
    x+=12;
    if (large) add(Action::Downloads,L"下载  ·  单击查看最近项目，右键打开文件夹");
    add(Action::Trash,L"回收站");
    out.bounds={(width-x-10)/2,bottom-65,x+10,60};
    DockMotion::Prepare(out,width,magnify,peak);
    return out;
}

Box PreviewArea(Box card) {
    if (card.w<=0 || card.h<=0) return {};
    return {card.x+std::min(10,card.w/3),card.y+std::min(2,card.h/4),
            std::max(1,card.w-14),std::max(1,card.h-14)};
}

Box BadgeArea(Box card) {
    const int size=std::min({30,card.w,card.h});
    if (size<=0) return {};
    return {card.x+std::min(1,card.w-size),card.bottom()-size-std::min(1,card.h-size),size,size};
}

Layout Model::Rail(bool expanded,HMONITOR screen,int availableHeight,int offset,HWND foregroundOverride) const {
    Layout out;
    out.collapsed=!expanded;
    if (availableHeight<=0) return out;
    auto apps=Applications(screen,false);
    // 切换目标即便已最小化，也按即将恢复处理。目标已消失时沿用真实前台。
    auto foreground=foregroundOverride
        ?std::ranges::find(windows,foregroundOverride,&WindowItem::handle):windows.end();
    if (foreground==windows.end()) {
        foreground=std::ranges::find_if(windows,[&](const auto& item) {
            return item.isActive && !item.isMinimized && OnScreen(item,screen);
        });
    }
    // 自动收窗仅决定窗口状态。预览始终只显示本屏的后台应用。
    if (foreground!=windows.end() && OnScreen(*foreground,screen))
        std::erase_if(apps,[&](int i){return SameApp(windows[i],*foreground);});
    if (!foregroundOverride) {
        for (const auto& front:windows)
            if (front.stillOnStage && !front.isMinimized && OnScreen(front,screen))
                std::erase_if(apps,[&](int i){return SameApp(windows[i],front);});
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
    out.bounds={0,(availableHeight-h)/2,expanded?cardWidth+6:4,h};
    if (!expanded) return out;

    out.viewport={6,0,cardWidth,h};
    out.buttons.reserve(show);
    for (int row=0;row<show;++row) {
        const Box card{6,row*(cardHeight+gap),cardWidth,cardHeight};
        out.buttons.push_back({card,Action::Switch,apps[out.offset+row],{}});
    }
    return out;
}
} // namespace lume
