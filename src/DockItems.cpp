#include "Model.h"
#include "DockMotion.h"
#include <algorithm>

namespace lume {
namespace {
constexpr size_t maxPins=128;
bool explorerPath(const std::wstring& path) {
    return !_wcsicmp(path.c_str()+(path.find_last_of(L"\\/")+1),L"explorer.exe");
}
struct DockCapacity { int size,visible; };
DockCapacity fit(int width,int count,int fixed) {
    const int preferred=width>=580?54:42;
    const int margin=std::min(width/5,preferred*2+8);
    const int space=width-margin-44;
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
HICON Model::DockIcon(int slot) const {
    const int i=DockWindow(slot);
    if (i>=0 && size_t(i)<windows.size() && windows[i].icon && !windows[i].genericIcon) return windows[i].icon;
    if (Pinned(slot) && pins[slot].icon) return pins[slot].icon.get();
    return i>=0 && size_t(i)<windows.size()?windows[i].icon:nullptr;
}

void Model::UpdatePrimaryDock() {
    primaryDock_=displays.empty()?nullptr:displays.front();
    dockApps=Applications(primaryDock_,true);
    explorer=-1;
    for (auto& pin:pins) pin.window=-1;
    std::erase_if(dockApps,[&](int i) {
        const auto& w=windows[i];
        if (explorerPath(w.exePath)) {explorer=i;return true;}
        for (auto& pin:pins) if (pin.target.Matches(w)) {
            pin.window=i;
            return true;
        }
        return false;
    });
    // 主屏已有同应用时优先选它。只在副屏运行的常驻应用仍可切回原窗口。
    for (auto& pin:pins) {
        if (pin.window<0) {
            for (int i=0;i<static_cast<int>(windows.size());++i) {
                if (!pin.target.Matches(windows[i])) continue;
                if (pin.window<0 || windows[i].isActive) pin.window=i;
                if (windows[i].isActive) break;
            }
        }
        if (pin.window<0 || pin.icon) continue;
        const auto& w=windows[pin.window];
        if (w.icon && !w.genericIcon) {
            if (auto copy=CopyIcon(w.icon)) pin.icon.reset(copy,DestroyIcon);
        }
    }
}

bool Model::AddPin(DockTarget target) {
    if (pins.size()>=maxPins || target.name.empty() || !target.Valid() || explorerPath(target.path) ||
        std::ranges::any_of(pins,[&](const DockPin& p){return target.Same(p.target);})) return false;
    if (!target.appId.empty()) target.path.clear();
    pins.push_back({std::move(target)});
    return true;
}

bool Model::CanPin(int slot) const {
    if (Pinned(slot)) return true;
    const int index=DockWindow(slot);
    return index>=0 && size_t(index)<windows.size() && pins.size()<maxPins &&
        DockTarget::From(windows[index]).Valid();
}

bool Model::MoveDockItem(int slot,DockDrop drop) {
    if (slot<0 || slot>=DockCount() || drop.position<0) return false;
    const bool wasPinned=Pinned(slot);
    const int i=DockWindow(slot);
    if (drop.pin) {
        const int end=PinnedCount()-(wasPinned?1:0);
        const int to=std::min(drop.position,end);
        if (!wasPinned) {
            if (i<0 || size_t(i)>=windows.size() || !AddPin(DockTarget::From(windows[i]))) return false;
            slot=end;
        } else if (slot==to) return false;
        if (slot<to) std::rotate(pins.begin()+slot,pins.begin()+slot+1,pins.begin()+to+1);
        if (slot>to) std::rotate(pins.begin()+to,pins.begin()+slot,pins.begin()+slot+1);
        firstDock=std::min(firstDock,to);
    } else {
        const int count=static_cast<int>(dockApps.size());
        const int to=std::min(drop.position,count-(wasPinned?0:1));
        if (wasPinned) pins.erase(pins.begin()+slot);
        else if (slot-PinnedCount()==to) return false;
        if (i>=0 && size_t(i)<windows.size() && OnScreen(windows[i],primaryDock_)) {
            // 同应用多个窗口作为一组移动。最近使用顺序独立，不改变台前调度的顺序。
            auto group=[&](HWND handle,int index) {
                if (index<0) return false;
                auto w=std::ranges::find(windows,handle,&WindowItem::handle);
                return w!=windows.end() && OnScreen(*w,primaryDock_) && SameApp(*w,windows[index]);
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
    return true;
}

Layout Model::Dock(double magnify,double peak) {
    Layout out;
    if (primaryDock_!=(displays.empty()?nullptr:displays.front())) UpdatePrimaryDock();
    const int count=DockCount();
    const bool large=width>=460;
    const auto [size,show]=fit(width,count,large?4:3);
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
    if (explorer>=0) add(Action::Switch,L"资源管理器",explorer);
    else add(Action::Directory,L"资源管理器");
    add(Action::Start,L"开始菜单");
    if (arrows) add(Action::Previous,L"上一项",0,24);
    for (int slot=firstDock;slot<firstDock+show;++slot) {
        if (slot==std::max(firstDock,PinnedCount())) x+=12;
        const int index=DockWindow(slot);
        if (index>=0) add(Action::Switch,AppTip(index),index);
        else add(Action::LaunchPin,pins[slot].target.name,slot);
        out.buttons.back().dockSlot=slot;
    }
    // 最后一个临时应用转为常驻时，分隔线移至末端，玻璃底板保持原宽。
    if (show && firstDock+show<=PinnedCount()) x+=12;
    if (arrows) add(Action::Next,L"下一项",0,24);
    x+=12;
    if (large) add(Action::Downloads,L"下载  ·  单击查看最近项目，右键打开文件夹");
    add(Action::Trash,L"回收站");
    out.bounds={(width-x-10)/2,bottom-65,x+10,60};
    DockMotion::Prepare(out,width,magnify,peak);
    return out;
}

} // namespace lume
