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
// 预览高度与程序坞一致，左右各保留四个逻辑像素的间隔。
int previewSpan(const WindowItem& item) {
    auto [w,h]=item.previewSize;
    if ((!w || !h) && item.Identity().Live()) {
        WINDOWPLACEMENT placement{sizeof(placement)};
        if (GetWindowPlacement(item.handle,&placement)) {
            auto r=placement.rcNormalPosition;
            MONITORINFO monitor{sizeof(monitor)};
            if ((placement.flags&WPF_RESTORETOMAXIMIZED) &&
                GetMonitorInfoW(MonitorFromWindow(item.handle,MONITOR_DEFAULTTONEAREST),&monitor)) r=monitor.rcWork;
            w=r.right-r.left;
            h=r.bottom-r.top;
        }
    }
    if (w<2 || h<2) return 115;
    return std::max(10,MulDiv(60,w,h))+8;
}
struct DockCapacity {
    int size{},visible{},offset{},last{};
    std::vector<int> previews;
};
DockCapacity fit(const Model& model,int reveal=-1) {
    const int width=model.DockWidth(),regular=model.DockCount();
    const int count=regular+int(model.minimized.size());
    const int fixed=(width>=460?5:4)-int(!model.missionPinned);
    const int preferred=width>=580?54:42;
    const int margin=std::min({width/5,preferred*2+8,std::max(0,width-150)});
    const int space=width-margin-20-2*dockDivider-(model.minimized.empty()?0:dockDivider);
    const int normal=preferred-4;
    DockCapacity result;
    result.previews.reserve(model.minimized.size());
    int previewWidth=0;
    for (const int index:model.minimized) {
        const int span=previewSpan(model.windows[index]);
        result.previews.push_back(span);
        previewWidth+=span;
    }
    const int all=(space-previewWidth)/(fixed+regular);
    if ((count<=1 && model.minimized.empty()) || all>=normal) {
        result.size=std::clamp(all,1,preferred);
        result.visible=count;
        return result;
    }
    const int room=std::max(fixed+1,space-48);
    if (model.minimized.empty()) {
        int show=std::max(1,room/normal-fixed);
        if (show==1 && room/(fixed+2)>=32) show=2;
        result.visible=std::min(show,count);
        result.size=std::clamp((show>=count?space:room)/(fixed+result.visible),1,preferred);
        result.last=count-result.visible;
        result.offset=std::clamp(model.firstDock,0,result.last);
        if (reveal>=0) result.offset=std::clamp(result.offset,reveal-result.visible+1,reveal);
        return result;
    }
    // 页首与页尾都按真实宽度计算。即使最后一项是超宽窗口，也能单独滚动到它。
    const int reserve=std::min({115,*std::ranges::max_element(result.previews),room/2});
    result.size=std::clamp(std::min(room/(fixed+1),(room-reserve)/fixed),1,preferred);
    const int available=room-fixed*result.size;
    for (int& span:result.previews) span=std::min(span,available);
    auto span=[&](int slot) {return slot<regular?result.size:result.previews[slot-regular];};
    auto start=[&](int end) {
        int left=available;
        while (end && (left-=span(end-1))>=0) --end;
        return end;
    };
    result.last=start(count);
    result.offset=std::clamp(model.firstDock,0,result.last);
    if (reveal>=0) result.offset=std::clamp(result.offset,start(reveal+1),reveal);
    int left=available;
    for (int i=result.offset;i<count && (left-=span(i))>=0;++i) ++result.visible;
    return result;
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

const WindowItem* Model::DockItem(const Button& button) const {
    if (button.action==Action::Switch || button.action==Action::RestoreWindow) return DockItem(button.index);
    if (button.action==Action::LaunchPin && Pinned(button.index)) return DockItem(pins[button.index].window);
    return nullptr;
}

bool Model::DockIncludes(int index) const {
    const auto* w=DockItem(index);
    return w && !(w->dialog && explorerPath(w->exePath)) && (dockDesktops || size_t(index)<windows.size()) &&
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
    std::wstring tip=w->title.empty()?w->appName:w->title;
    if (size_t(index)>=windows.size() || !OnScreen(*w,primaryDock_)) {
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
    dockVisibleApplied_=showDock;
    dockApps.clear();
    minimized.clear();
    explorer=-1;
    for (auto& pin:pins) pin.window=-1;

    // 每扇窗口只占一个入口。先保留常驻和资源管理器的固定位置，再把其余手动
    // 最小化的窗口移到预览区。order 仍保留原位置，恢复后图标可原位归队。
    const int count=WindowCount();
    dockApps.reserve(count);
    std::unordered_map<HWND,int> indices;
    indices.reserve(count);
    for (int i=0;i<count;++i) if (DockIncludes(i)) indices.emplace(DockItem(i)->handle,i);
    for (auto& pin:pins) {
        const auto found=indices.find(pin.bound.handle);
        if (found==indices.end()) continue;
        const auto& item=*DockItem(found->second);
        if (item.Identity()==pin.bound && pin.target.Matches(item)) pin.window=found->second;
    }
    for (auto handle:order) {
        const auto found=indices.find(handle);
        if (found==indices.end()) continue;
        const int i=found->second;
        const auto& w=*DockItem(i);
        if (explorer<0 && explorerPath(w.exePath)) {
            explorer=i;
            continue;
        }
        auto pin=std::ranges::find_if(pins,[&](const auto& p){return p.target.Matches(w);});
        if (pin!=pins.end() && (pin->window<0 || pin->window==i)) {
            pin->window=i;
            pin->bound=w.Identity();
            continue;
        }
        if (size_t(i)<windows.size() && MinimizedInDock(w)) minimized.push_back(i);
        else dockApps.push_back(i);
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
    pins.back().bound=item.Identity();
    UpdatePrimaryDock();
    firstDock=fit(*this,PinnedCount()-1).offset;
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
    return app && CanPin(DockTarget::From(*app));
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
            pins.back().bound=app->Identity();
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
            // 相同应用的窗口也只移动本次拖动的一扇。
            const auto moving=DockItem(i)->handle;
            HWND before{};
            int position=0;
            for (int other:dockApps) if (other!=i && position++==to) {
                before=DockItem(other)->handle;
                break;
            }
            std::erase(order,moving);
            const auto at=std::ranges::find(order,before);
            order.insert(at,moving);
        }
    }
    UpdatePrimaryDock();
    if (!drop.pin && std::ranges::find(minimized,i)!=minimized.end()) RevealMinimized(i);
    else if (landing>=0 && landing<DockCount()) {
        // 当另一组在翻页箭头后时，松手后仍将落点保留在可见范围内。
        firstDock=fit(*this,landing).offset;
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
    if (index<0 || size_t(index)>=windows.size() || !MinimizedInDock(windows[index])) return;
    const auto pin=std::ranges::find(pins,index,&DockPin::window);
    if (pin!=pins.end()) {
        firstDock=fit(*this,int(pin-pins.begin())).offset;
        return;
    }
    auto it=std::ranges::find(minimized,index);
    if (it==minimized.end()) return;
    const auto slot=DockCount()+int(it-minimized.begin());
    firstDock=fit(*this,slot).offset;
}

Layout Model::Dock(double magnify,double peak) {
    Layout out;
    if (!showDock) return out;
    if (primaryDock_!=(displays.empty()?nullptr:displays.front()) ||
        dockScreensApplied_!=dockScreens || dockDesktopsApplied_!=dockDesktops || dockVisibleApplied_!=showDock)
        UpdatePrimaryDock();
    const int regular=DockCount();
    const int count=regular+static_cast<int>(minimized.size());
    const int available=DockWidth();
    const bool large=available>=460;
    const auto page=fit(*this);
    const auto size=page.size,show=page.visible;
    const bool arrows=page.last>0;
    out.count=count;
    out.maxOffset=page.last;
    out.offset=firstDock=page.offset;
    const int bottom=dockBottom?dockBottom:height;
    int x=10;
    auto add=[&](Action a,std::wstring tip,int index=0,int span=0) {
        if (!span) span=size;
        out.buttons.push_back({{x,2,span,56},a,index,std::move(tip)});
        x+=span;
    };
    auto switchTip=[&](int index) {
        auto tip=AppTip(index);
        return size_t(index)<windows.size() && MinimizedInDock(windows[index])?L"还原 · "+tip:tip;
    };
    if (explorer>=0) add(Action::Switch,switchTip(explorer),explorer);
    else add(Action::Directory,L"资源管理器");
    add(Action::Start,L"开始菜单");
    if (missionPinned) add(Action::Mission,L"调度中心  ·  单击摊开所有窗口，右键查看更多选项");
    if (arrows) add(Action::Previous,L"上一项",0,24);
    for (int slot=firstDock;slot<firstDock+show;++slot) {
        if (slot>=regular) {
            if (slot==std::max(firstDock,regular)) x+=dockDivider;
            const int index=minimized[slot-regular];
            const auto& item=windows[index];
            add(Action::RestoreWindow,L"还原 · "+(item.title.empty()?item.appName:item.title),index,page.previews[slot-regular]);
            out.buttons.back().box.y=0;
            out.buttons.back().box.h=60;
            continue;
        }
        if (slot==std::max(firstDock,PinnedCount())) x+=dockDivider;
        const int index=DockWindow(slot);
        if (index>=0) add(Action::Switch,switchTip(index),index);
        else add(Action::LaunchPin,pins[slot].target.name,slot);
        out.buttons.back().dockSlot=slot;
    }
    // 最后一个临时应用转为常驻时，分隔线移至末端，玻璃底板保持原宽。
    if (show && firstDock+show<=PinnedCount()) x+=dockDivider;
    if (arrows) add(Action::Next,L"下一项",0,24);
    x+=dockDivider;
    if (large) add(Action::Downloads,L"下载  ·  单击查看最近项目，右键打开文件夹");
    add(Action::Trash,L"回收站");
    // 应用不多时仍然以整块屏幕为中心。拥挤时向左让出系统区和放大所需的空间。
    const int w=x+10;
    const int wing=std::min(48,std::max(0,(available-w)/2));
    const int left=std::max(0,std::min((width-w)/2,available-w-wing));
    out.bounds={left,bottom-65,w,60};
    DockMotion::Prepare(out,available,dockMagnify?magnify:0.,peak,dockZoom);
    return out;
}

} // namespace lume
