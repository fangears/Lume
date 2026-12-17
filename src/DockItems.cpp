#include "Model.h"
#include "DockMotion.h"
#include <algorithm>
#include <unordered_map>

namespace lume {
namespace {
constexpr size_t maxPins=128;
bool explorerPath(const std::wstring& path) {
    return !_wcsicmp(path.c_str()+(path.find_last_of(L"\\/")+1),L"explorer.exe");
}
struct DockCapacity { int size,visible; };
DockCapacity fit(int width,int count,bool minimized) {
    const int fixed=width>=460?5:4;
    if (minimized) width-=dockDivider;
    const int preferred=width>=580?54:42;
    const int margin=std::min(width/5,preferred*2+8);
    const int space=width-margin-20-2*dockDivider;
    const int normal=preferred-4;
    const int all=space/(fixed+count);
    if (count<=1 || all>=normal) return {std::clamp(all,1,preferred),count};
    const int room=space-48;
    int show=std::max(1,room/normal-fixed);
    if (show==1 && room/(fixed+2)>=32) show=2;
    show=std::min(show,count);
    const int size=(show==count?space:room)/(fixed+show);
    return {std::clamp(size,1,preferred),show};
}
} // namespace

int Model::DockWindow(int slot) const {
    if (slot<0 || slot>=DockCount()) return -1;
    return Pinned(slot)?pins[slot].window:dockApps[slot-PinnedCount()];
}

const WindowItem* Model::DockItem(int index) const {
    if (index<0 || index>=WindowCount()) return nullptr;
    if (size_t(index)<windows.size()) return &windows[index];
    return &otherWindows[index-windows.size()];
}

bool Model::DockIncludes(int index) const {
    const auto* w=DockItem(index);
    return w && (dockDesktops || size_t(index)<windows.size()) &&
           (dockScreens || OnScreen(*w,primaryDock_));
}

std::vector<int> Model::DockMembers(int index) const {
    std::vector<int> members;
    const auto* selected=DockItem(index);
    if (!selected) return members;
    for (int i=0;i<WindowCount();++i) {
        if (DockIncludes(i) && SameApp(*selected,*DockItem(i))) members.push_back(i);
    }
    return members;
}

std::wstring Model::DockLocation(int index) const {
    const auto* item=DockItem(index);
    if (!item) return {};
    std::wstring where;
    const bool away=size_t(index)>=windows.size();
    if (away || desktopCount>1 || !otherWindows.empty()) {
        const int number=away?item->desktopIndex:desktopIndex;
        where=number>0?L"桌面 "+std::to_wstring(number):away?L"其他桌面":L"当前桌面";
    }
    if (displays.size()>1) {
        const auto it=std::ranges::find(displays,item->monitor?item->monitor:displays.front());
        if (it!=displays.end()) {
            if (!where.empty()) where+=L" · ";
            where+=it==displays.begin()?L"主屏":L"屏幕 "+std::to_wstring(it-displays.begin()+1);
        }
    }
    return where;
}

std::wstring Model::AppTip(int index) const {
    const auto* w=DockItem(index);
    if (!w) return {};
    std::wstring tip=w->appName;
    int count=0;
    for (int i=0;i<WindowCount();++i)
        if (DockIncludes(i) && SameApp(*w,*DockItem(i))) ++count;
    if (count>1) tip+=L"  ·  "+std::to_wstring(count)+L" 个窗口";
    else if (size_t(index)>=windows.size() || !OnScreen(*w,primaryDock_)) {
        const auto where=DockLocation(index);
        if (!where.empty()) tip+=L"  ·  "+where;
    }
    return tip;
}

HICON Model::DockIcon(int slot) const {
    const auto* w=DockItem(DockWindow(slot));
    if (w && w->icon && !w->genericIcon) return w->icon;
    if (Pinned(slot) && pins[slot].icon) return pins[slot].icon.get();
    return w?w->icon:nullptr;
}

void Model::UpdatePrimaryDock() {
    primaryDock_=displays.empty()?nullptr:displays.front();
    dockScreensApplied_=dockScreens;
    dockDesktopsApplied_=dockDesktops;
    dockApps.clear();
    minimized.clear();
    explorer=-1;
    for (auto& pin:pins) pin.window=-1;

    // 图标位置由用户拖动顺序决定，实际目标优先选当前桌面最近使用的窗口。
    const int count=WindowCount();
    dockApps.reserve(count);
    const auto priority=[&](int i) {
        const auto& w=*DockItem(i);
        if (size_t(i)>=windows.size()) return 0;
        if (w.isActive && !w.isMinimized) return 6;
        if (w.stillOnStage && !w.isMinimized) return 5;
        if (w.isMinimized) return w.stageParked?2:1;
        return 3+int(OnScreen(w,primaryDock_));
    };
    auto prefer=[&](int candidate,int current) {
        if (current<0) return true;
        const int a=priority(candidate),b=priority(current);
        if (a!=b) return a>b;
        const auto first=DockItem(candidate)->handle,second=DockItem(current)->handle;
        for (const auto h:recent) if (h==first || h==second) return h==first;
        return candidate<current;
    };
    std::unordered_map<HWND,int> indices;
    indices.reserve(count);
    for (int i=0;i<count;++i) if (DockIncludes(i)) indices.emplace(DockItem(i)->handle,i);
    for (auto handle:order) {
        const auto found=indices.find(handle);
        if (found==indices.end()) continue;
        const int i=found->second;
        const auto& w=*DockItem(i);
        const bool local=size_t(i)<windows.size();
        // 运行标记属于应用。手动最小化另有单窗还原入口，台前调度收起时只保留应用图标。
        if (local && MinimizedInDock(w)) minimized.push_back(i);
        if (explorerPath(w.exePath)) {
            if (prefer(i,explorer)) explorer=i;
            continue;
        }
        auto pinned=std::ranges::find_if(pins,[&](const auto& p){return p.target.Matches(w);});
        if (pinned!=pins.end()) {
            if (prefer(i,pinned->window)) pinned->window=i;
            continue;
        }
        auto app=std::ranges::find_if(dockApps,[&](int other){return SameApp(w,*DockItem(other));});
        if (app==dockApps.end()) dockApps.push_back(i);
        else if (prefer(i,*app)) *app=i;
    }
    for (auto& pin:pins) {
        const auto* w=DockItem(pin.window);
        if (w && !pin.icon && w->icon && !w->genericIcon) {
            if (auto copy=CopyIcon(w->icon)) pin.icon.reset(copy,DestroyIcon);
        }
    }
}

bool Model::CanPin(const DockTarget& target) const {
    return pins.size()<maxPins && !target.name.empty() && target.Valid() && !explorerPath(target.path) &&
        std::ranges::none_of(pins,[&](const DockPin& p){return target.Same(p.target);});
}

bool Model::PinWindow(const WindowItem& item) {
    if (!AddPin(DockTarget::From(item))) return false;
    UpdatePrimaryDock();
    return true;
}

bool Model::AddPin(DockTarget target) {
    if (!CanPin(target)) return false;
    if (!target.appId.empty()) target.path.clear();
    pins.push_back({std::move(target)});
    return true;
}

bool Model::CanPin(int slot) const {
    if (Pinned(slot)) return true;
    const auto* app=DockItem(DockWindow(slot));
    return app && pins.size()<maxPins && DockTarget::From(*app).Valid();
}

bool Model::MoveDockItem(int slot,DockDrop drop) {
    if (slot<0 || slot>=DockCount() || drop.position<0) return false;
    const bool wasPinned=Pinned(slot);
    const int i=DockWindow(slot);
    int landing=-1;
    if (drop.pin) {
        const int end=PinnedCount()-(wasPinned?1:0);
        const int to=std::min(drop.position,end);
        if (!wasPinned) {
            const auto* app=DockItem(i);
            if (!app || !AddPin(DockTarget::From(*app))) return false;
            slot=end;
        } else if (slot==to) return false;
        if (slot<to) std::rotate(pins.begin()+slot,pins.begin()+slot+1,pins.begin()+to+1);
        if (slot>to) std::rotate(pins.begin()+to,pins.begin()+slot,pins.begin()+slot+1);
        landing=to;
    } else {
        const int count=static_cast<int>(dockApps.size());
        const int to=std::min(drop.position,count-(wasPinned?0:1));
        if (wasPinned) pins.erase(pins.begin()+slot);
        else if (slot-PinnedCount()==to) return false;
        if (DockIncludes(i)) {
            landing=PinnedCount()+to;
            // 同应用多个窗口作为一组移动。最近使用顺序独立，不改变台前调度的顺序。
            auto group=[&](HWND handle,int index) {
                if (index<0) return false;
                for (int n=0;n<WindowCount();++n) {
                    const auto* w=DockItem(n);
                    if (w->handle==handle) return SameApp(*w,*DockItem(index));
                }
                return false;
            };
            int before=-1,position=0;
            for (int other:dockApps) if (other!=i && position++==to) {before=other;break;}
            std::vector<HWND> moving;
            std::erase_if(order,[&](HWND h) {
                if (!group(h,i)) return false;
                moving.push_back(h);
                return true;
            });
            auto at=std::ranges::find_if(order,[&](HWND h){return group(h,before);});
            order.insert(at,moving.begin(),moving.end());
        }
    }
    UpdatePrimaryDock();
    if (landing>=0 && landing<DockCount()) {
        // 当另一组在翻页箭头后时，松手后仍将落点保留在可见范围内。
        const int visible=fit(width,DockCount()+int(minimized.size()),!minimized.empty()).visible;
        firstDock=std::clamp(firstDock,landing-visible+1,landing);
    }
    return true;
}

int Model::NewlyMinimized(std::span<const WindowItem> next) const {
    // 只在同一应用窗口从可见变为手动最小化时收起。不为首次枚举或批量收窗播放动效。
    if (!showDock) return -1;
    int found=-1;
    for (int i=0;i<int(next.size());++i) {
        const auto& item=next[i];
        if (!MinimizedInDock(item) || !item.handle || !item.processId) continue;
        const auto before=std::ranges::find(windows,item.handle,&WindowItem::handle);
        if (before==windows.end() || before->Identity()!=item.Identity() || before->isMinimized || before->stageParked) continue;
        if (found>=0) return -1;
        found=i;
    }
    return found;
}

void Model::RevealMinimized(int index) {
    auto it=std::ranges::find(minimized,index);
    if (it==minimized.end()) return;
    const auto slot=DockCount()+int(it-minimized.begin());
    const auto visible=fit(width,DockCount()+int(minimized.size()),true).visible;
    firstDock=std::clamp(firstDock,slot-visible+1,slot);
}

Layout Model::Dock(double magnify,double peak) {
    Layout out;
    if (!showDock) return out;
    if (primaryDock_!=(displays.empty()?nullptr:displays.front()) ||
        dockScreensApplied_!=dockScreens || dockDesktopsApplied_!=dockDesktops) UpdatePrimaryDock();
    const int regular=DockCount();
    const int count=regular+static_cast<int>(minimized.size());
    const bool large=width>=460;
    const auto [size,show]=fit(width,count,!minimized.empty());
    const bool arrows=count>show;
    out.count=count;
    out.maxOffset=count-show;
    out.offset=firstDock=std::clamp(firstDock,0,out.maxOffset);
    const int bottom=dockBottom?dockBottom:height;
    int x=10;
    auto add=[&](Action a,std::wstring tip,int index=0,int span=0) {
        if (!span) span=size;
        out.buttons.push_back({{x,2,span,56},a,index,std::move(tip)});
        x+=span;
    };
    if (explorer>=0) add(Action::Switch,AppTip(explorer),explorer);
    else add(Action::Directory,L"资源管理器");
    add(Action::Start,L"开始菜单");
    add(Action::Mission,L"调度中心  ·  单击摊开所有应用，右击设置快捷键");
    if (arrows) add(Action::Previous,L"上一项",0,24);
    for (int slot=firstDock;slot<firstDock+show;++slot) {
        if (slot>=regular) {
            if (slot==std::max(firstDock,regular)) x+=dockDivider;
            const int index=minimized[slot-regular];
            const auto& item=windows[index];
            add(Action::RestoreWindow,L"还原 · "+(item.title.empty()?item.appName:item.title),index);
            continue;
        }
        if (slot==std::max(firstDock,PinnedCount())) x+=dockDivider;
        const int index=DockWindow(slot);
        if (index>=0) add(Action::Switch,AppTip(index),index);
        else add(Action::LaunchPin,pins[slot].target.name,slot);
        out.buttons.back().dockSlot=slot;
    }
    // 最后一个临时应用转为常驻时，分隔线移至末端，玻璃底板保持原宽。
    if (show && firstDock+show<=PinnedCount()) x+=dockDivider;
    if (arrows) add(Action::Next,L"下一项",0,24);
    x+=dockDivider;
    if (large) add(Action::Downloads,L"下载  ·  单击查看最近项目，右键打开文件夹");
    add(Action::Trash,L"回收站");
    out.bounds={(width-x-10)/2,bottom-65,x+10,60};
    DockMotion::Prepare(out,width,dockMagnify?magnify:0.,peak,dockZoom);
    return out;
}

} // namespace lume
